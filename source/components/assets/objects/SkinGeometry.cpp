#include "SkinGeometry.h"
#include "components/commandBuffer/CommandBuffer.h"
#include "components/commandBuffer/SingleUseCommandBuffer.h"
#include "components/logicalDevice/LogicalDevice.h"
#include "components/physicalDevice/PhysicalDevice.h"
#include "components/pipelines/implementations/vertexInputs/Vertex.h"
#include "utilities/Buffers.h"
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
                             RigSkin skin)
    : DeviceObject(logicalDevice),
      m_skin(std::move(skin))
  {
    createBuffers();
    upload(commandPool);

    m_countedBytes = static_cast<int64_t>(m_buffers.restMemory.getSize() + m_buffers.influenceMemory.getSize() +
                                          m_buffers.firstDeltaMemory.getSize() + m_buffers.deltaMemory.getSize() +
                                          m_buffers.indexMemory.getSize());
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
    createDeviceBuffer(m_logicalDevice, std::span(m_skin.geometry->indices).size_bytes(),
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
      m_blasSizes = getRefitBlasSizes(*m_logicalDevice, getVertexCount(), getIndexCount() / 3);
    }
  }

  void SkinGeometry::upload(const vk::CommandPool commandPool) const
  {
    const std::array parts {
      UploadPart { .bytes = std::as_bytes(std::span(m_skin.geometry->vertices)), .target = *m_buffers.rest },
      UploadPart { .bytes = std::as_bytes(std::span(m_skin.vertices)), .target = *m_buffers.influences },
      UploadPart { .bytes = std::as_bytes(std::span(m_skin.geometry->indices)), .target = *m_buffers.indices },
      UploadPart { .bytes = std::as_bytes(std::span(m_skin.shapes.firstDeltas)), .target = *m_buffers.firstDeltas },
      UploadPart { .bytes = std::as_bytes(std::span(m_skin.shapes.deltas)), .target = *m_buffers.deltas }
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
        // A skin without shapes has no buffers for them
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

  uint32_t SkinGeometry::getIndexCount() const
  {
    return static_cast<uint32_t>(m_skin.geometry->indices.size());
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

  vk::DeviceAddress SkinGeometry::getIndexAddress() const
  {
    return m_buffers.indexAddress;
  }

  const RefitBlasSizes& SkinGeometry::getBlasSizes() const
  {
    return m_blasSizes;
  }

} // namespace vke
