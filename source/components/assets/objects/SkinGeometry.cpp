#include "SkinGeometry.h"
#include "RigSmoothing.h"
#include "SkinLevels.h"
#include "components/commandBuffer/CommandBuffer.h"
#include "components/commandBuffer/SingleUseCommandBuffer.h"
#include "components/logicalDevice/LogicalDevice.h"
#include "components/physicalDevice/PhysicalDevice.h"
#include "components/pipelines/implementations/vertexInputs/Vertex.h"
#include "utilities/Buffers.h"
#include <glm/geometric.hpp>
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstring>
#include <utility>

namespace vke {

  namespace {

    struct UploadPart {
      std::span<const std::byte> bytes;
      vk::Buffer target;
    };

    void createDeviceBuffer(const std::shared_ptr<LogicalDevice>& logicalDevice,
                            const vk::DeviceSize size,
                            const vk::BufferUsageFlags usage,
                            vk::raii::Buffer& buffer,
                            PooledMemory& memory)
    {
      Buffers::createBuffer(logicalDevice, size, usage | vk::BufferUsageFlagBits::eTransferDst,
                            vk::MemoryPropertyFlagBits::eDeviceLocal, buffer, memory);
    }

    // Puts the array at the end, where a shader may read any of them by address, and returns where
    template <typename Element>
    [[nodiscard]] vk::DeviceSize append(std::vector<std::byte>& bytes,
                                        const std::vector<Element>& elements)
    {
      constexpr size_t alignment = 16;
      const size_t offset = (bytes.size() + alignment - 1) / alignment * alignment;
      const std::span<const std::byte> added = std::as_bytes(std::span(elements));

      bytes.resize(offset);
      bytes.insert(bytes.end(), added.begin(), added.end());

      return offset;
    }

    [[nodiscard]] float measureLargestOffset(const std::vector<SmoothedPoint>& points)
    {
      float largest = 0.0f;

      for (const SmoothedPoint& point : points)
      {
        largest = std::max(largest, glm::length(point.offset));
      }

      return largest;
    }

    // How far each shape of weight 1 moves a vertex at most
    [[nodiscard]] std::vector<float> measureShapeLengths(const SkinShapes& shapes)
    {
      std::vector<float> lengths(shapes.shapes.size());

      for (const ShapeDelta& delta : shapes.deltas)
      {
        lengths[delta.shape] = std::max(lengths[delta.shape], glm::length(delta.position));
      }

      return lengths;
    }

    // Before all that reads the buffers, which is rays too where the device traces them
    void recordUploadedBarrier(const CommandBuffer& commandBuffer,
                               const bool rayTracing)
    {
      vk::PipelineStageFlags2 readers = vk::PipelineStageFlagBits2::eComputeShader |
                                        vk::PipelineStageFlagBits2::eVertexInput;

      if (rayTracing)
      {
        readers |= vk::PipelineStageFlagBits2::eAccelerationStructureBuildKHR |
                   vk::PipelineStageFlagBits2::eRayTracingShaderKHR;
      }

      const vk::MemoryBarrier2 barrier {
        .srcStageMask = vk::PipelineStageFlagBits2::eCopy,
        .srcAccessMask = vk::AccessFlagBits2::eTransferWrite,
        .dstStageMask = readers,
        .dstAccessMask = vk::AccessFlagBits2::eShaderRead | vk::AccessFlagBits2::eIndexRead
      };

      commandBuffer.pipelineBarrier({ .memoryBarrierCount = 1, .pMemoryBarriers = &barrier });
    }

  } // namespace

  SkinGeometry::SkinGeometry(const std::shared_ptr<LogicalDevice>& logicalDevice,
                             const vk::CommandPool commandPool,
                             RigSkin skin,
                             SmoothedSkin smoothed,
                             const ModelLods& lods)
    : DeviceObject(logicalDevice),
      m_skin(std::move(skin))
  {
    SkinLevels ordered = orderSkinByLevels(m_skin, smoothed.vertices, lods);
    m_levels = std::move(ordered.levels);
    m_indices = std::move(ordered.indices);

    for (const ModelLod& lod : lods.levels)
    {
      m_lodErrorsSquared.push_back(lod.error * lod.error);
    }

    createBuffers();
    createSmoothing(smoothed);
    upload(commandPool);
    // Assigning {} would keep their memory
    std::vector<uint32_t>().swap(m_indices);
    std::vector<std::byte>().swap(m_smoothingBytes);

    m_countedBytes = static_cast<int64_t>(m_buffers.restMemory.getSize() + m_buffers.influenceMemory.getSize() +
                                          m_buffers.firstDeltaMemory.getSize() + m_buffers.deltaMemory.getSize() +
                                          m_buffers.indexMemory.getSize() + m_buffers.smoothingMemory.getSize());
    m_logicalDevice->addGeometryBytes(m_countedBytes, m_countedBytes);
  }

  SkinGeometry::~SkinGeometry()
  {
    if (m_logicalDevice)
    {
      m_logicalDevice->addGeometryBytes(-m_countedBytes, -m_countedBytes);
    }
  }

  void SkinGeometry::destroyVulkanObjects()
  {
    m_logicalDevice->addGeometryBytes(-m_countedBytes, -m_countedBytes);

    // Moved out, so its members are destroyed in reverse order of declaration
    const GpuBuffers destroyed = std::exchange(m_buffers, {});
  }

  void SkinGeometry::createBuffers()
  {
    constexpr vk::BufferUsageFlags readByAddress = vk::BufferUsageFlagBits::eStorageBuffer |
                                                   vk::BufferUsageFlagBits::eShaderDeviceAddress;
    const bool rayTracing = m_logicalDevice->getPhysicalDevice()->supportsRayTracing();
    const vk::BufferUsageFlags readByRays = rayTracing
      ? readByAddress | vk::BufferUsageFlagBits::eAccelerationStructureBuildInputReadOnlyKHR
      : vk::BufferUsageFlags {};

    createDeviceBuffer(m_logicalDevice, std::span(m_skin.geometry->vertices).size_bytes(), readByAddress,
                       m_buffers.rest, m_buffers.restMemory);
    createDeviceBuffer(m_logicalDevice, std::span(m_skin.vertices).size_bytes(), readByAddress,
                       m_buffers.influences, m_buffers.influenceMemory);
    createDeviceBuffer(m_logicalDevice, std::span(m_indices).size_bytes(),
                       vk::BufferUsageFlagBits::eIndexBuffer | readByRays, m_buffers.indices, m_buffers.indexMemory);

    m_buffers.restAddress = m_logicalDevice->getBufferDeviceAddress(*m_buffers.rest);
    m_buffers.influencesAddress = m_logicalDevice->getBufferDeviceAddress(*m_buffers.influences);

    if (!m_skin.shapes.deltas.empty())
    {
      createDeviceBuffer(m_logicalDevice, std::span(m_skin.shapes.firstDeltas).size_bytes(), readByAddress,
                         m_buffers.firstDeltas, m_buffers.firstDeltaMemory);
      createDeviceBuffer(m_logicalDevice, std::span(m_skin.shapes.deltas).size_bytes(), readByAddress,
                         m_buffers.deltas, m_buffers.deltaMemory);

      m_buffers.firstDeltasAddress = m_logicalDevice->getBufferDeviceAddress(*m_buffers.firstDeltas);
      m_buffers.deltasAddress = m_logicalDevice->getBufferDeviceAddress(*m_buffers.deltas);
    }

    if (rayTracing)
    {
      m_buffers.indexAddress = m_logicalDevice->getBufferDeviceAddress(*m_buffers.indices);

      for (const ModelLevel& level : m_levels)
      {
        m_blasSizes.push_back(getRefitBlasSizes(*m_logicalDevice, level.vertexCount, level.indexCount / 3));
      }
    }
  }

  void SkinGeometry::createSmoothing(const SmoothedSkin& smoothed)
  {
    if (smoothed.parts.empty())
    {
      return;
    }

    growJointBounds(smoothed.parts, m_skin.joints);

    const vk::DeviceSize vertexOffset = append(m_smoothingBytes, smoothed.vertices);
    const vk::DeviceSize pointOffset = append(m_smoothingBytes, smoothed.points);
    const vk::DeviceSize partOffset = append(m_smoothingBytes, smoothed.parts);

    createDeviceBuffer(m_logicalDevice, m_smoothingBytes.size(),
                       vk::BufferUsageFlagBits::eStorageBuffer | vk::BufferUsageFlagBits::eShaderDeviceAddress,
                       m_buffers.smoothing, m_buffers.smoothingMemory);

    const vk::DeviceAddress start = m_logicalDevice->getBufferDeviceAddress(*m_buffers.smoothing);

    m_smoothing = {
      .isSmoothed = true,
      .vertices = start + vertexOffset,
      .points = start + pointOffset,
      .parts = start + partOffset,
      .largestOffset = measureLargestOffset(smoothed.points),
      .shapeLengths = measureShapeLengths(m_skin.shapes)
    };
  }

  void SkinGeometry::upload(const vk::CommandPool commandPool) const
  {
    const std::array parts {
      UploadPart { .bytes = std::as_bytes(std::span(m_skin.geometry->vertices)), .target = *m_buffers.rest },
      UploadPart { .bytes = std::as_bytes(std::span(m_skin.vertices)), .target = *m_buffers.influences },
      UploadPart { .bytes = std::as_bytes(std::span(m_indices)), .target = *m_buffers.indices },
      UploadPart { .bytes = std::as_bytes(std::span(m_skin.shapes.firstDeltas)), .target = *m_buffers.firstDeltas },
      UploadPart { .bytes = std::as_bytes(std::span(m_skin.shapes.deltas)), .target = *m_buffers.deltas },
      UploadPart { .bytes = m_smoothingBytes, .target = *m_buffers.smoothing }
    };

    vk::DeviceSize size = 0;

    for (const UploadPart& part : parts)
    {
      size += part.bytes.size();
    }

    PooledMemory stagingMemory;
    vk::raii::Buffer staging = nullptr;
    Buffers::createBuffer(m_logicalDevice, size, vk::BufferUsageFlagBits::eTransferSrc,
                          vk::MemoryPropertyFlagBits::eHostVisible | vk::MemoryPropertyFlagBits::eHostCoherent,
                          staging, stagingMemory);

    auto* mapped = static_cast<std::byte*>(stagingMemory.map());
    const auto commandBuffer = SingleUseCommandBuffer(m_logicalDevice, commandPool,
                                                      m_logicalDevice->getGraphicsQueue());

    commandBuffer.record([&] {
      vk::DeviceSize offset = 0;

      for (const UploadPart& part : parts)
      {
        // A skin without shapes has no buffers for them, nor one that is not smoothed for that
        if (!part.target)
        {
          continue;
        }

        std::memcpy(mapped + offset, part.bytes.data(), part.bytes.size());
        commandBuffer.copyBuffer(*staging, part.target,
                                 vk::BufferCopy { .srcOffset = offset, .size = part.bytes.size() });
        offset += part.bytes.size();
      }

      recordUploadedBarrier(commandBuffer, m_buffers.indexAddress != 0);
    });
  }

  const RigSkin& SkinGeometry::getSkin() const
  {
    return m_skin;
  }

  std::span<const SkinJoint> SkinGeometry::getJoints() const
  {
    return m_skin.joints;
  }

  const SkinShapes& SkinGeometry::getShapes() const
  {
    return m_skin.shapes;
  }

  uint32_t SkinGeometry::getVertexCount() const
  {
    return static_cast<uint32_t>(m_skin.vertices.size());
  }

  std::span<const ModelLevel> SkinGeometry::getLevels() const
  {
    return m_levels;
  }

  std::span<const float> SkinGeometry::getLodErrorsSquared() const
  {
    return m_lodErrorsSquared;
  }

  vk::Buffer SkinGeometry::getIndices() const
  {
    return *m_buffers.indices;
  }

  vk::DeviceAddress SkinGeometry::getRestAddress() const
  {
    return m_buffers.restAddress;
  }

  vk::DeviceAddress SkinGeometry::getInfluencesAddress() const
  {
    return m_buffers.influencesAddress;
  }

  vk::DeviceAddress SkinGeometry::getFirstShapeDeltasAddress() const
  {
    return m_buffers.firstDeltasAddress;
  }

  vk::DeviceAddress SkinGeometry::getShapeDeltasAddress() const
  {
    return m_buffers.deltasAddress;
  }

  const SkinSmoothing& SkinGeometry::getSmoothing() const
  {
    return m_smoothing;
  }

  vk::DeviceAddress SkinGeometry::getIndexAddress() const
  {
    return m_buffers.indexAddress;
  }

  const RefitBlasSizes& SkinGeometry::getBlasSizes(const uint32_t level) const
  {
    static constexpr RefitBlasSizes none;

    return m_blasSizes.empty() ? none : m_blasSizes[level];
  }

} // namespace vke
