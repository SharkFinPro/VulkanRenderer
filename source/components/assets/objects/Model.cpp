#include "Model.h"
#include "ModelImport.h"
#include "components/commandBuffer/CommandBuffer.h"
#include "components/commandBuffer/SingleUseCommandBuffer.h"
#include "components/logicalDevice/DeviceMemoryAllocator.h"
#include "components/logicalDevice/LogicalDevice.h"
#include "components/physicalDevice/PhysicalDevice.h"
#include "components/uploadQueue/UploadQueue.h"
#include "utilities/Buffers.h"
#include "utilities/UvDensity.h"
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <stdexcept>
#include <utility>

namespace vke {

  namespace {
    // Compacting waits for a submission of its own, a stall a model created during play should not pay for less
    constexpr vk::DeviceSize s_minCompactionSaving = 64 * 1024;

    // Orders an acceleration structure build or copy before what reads its result
    void recordBlasBarrier(const CommandBuffer& commandBuffer)
    {
      // The build stage is that of the TLAS builds, the compacted size query and the copy; the traces run in the ray
      // tracing pipeline or in compute
      constexpr vk::MemoryBarrier2 barrier {
        .srcStageMask = vk::PipelineStageFlagBits2::eAccelerationStructureBuildKHR,
        .srcAccessMask = vk::AccessFlagBits2::eAccelerationStructureWriteKHR,
        .dstStageMask = vk::PipelineStageFlagBits2::eAccelerationStructureBuildKHR |
                        vk::PipelineStageFlagBits2::eRayTracingShaderKHR |
                        vk::PipelineStageFlagBits2::eComputeShader,
        .dstAccessMask = vk::AccessFlagBits2::eAccelerationStructureReadKHR
      };

      commandBuffer.pipelineBarrier({ .memoryBarrierCount = 1, .pMemoryBarriers = &barrier });
    }

    // Memory first, so that the buffer is destroyed before the memory bound to it
    struct ScratchBuffer {
      PooledMemory memory;
      vk::raii::Buffer buffer = nullptr;
    };

    ScratchBuffer createScratchBuffer(const std::shared_ptr<LogicalDevice>& logicalDevice,
                                      const vk::DeviceSize size)
    {
      ScratchBuffer scratch;

      Buffers::createBuffer(
        logicalDevice,
        size,
        vk::BufferUsageFlagBits::eStorageBuffer | vk::BufferUsageFlagBits::eShaderDeviceAddress,
        vk::MemoryPropertyFlagBits::eDeviceLocal,
        scratch.buffer,
        scratch.memory
      );

      return scratch;
    }

    // 0 when the query was not written
    vk::DeviceSize readCompactedSize(const LogicalDevice& logicalDevice,
                                     const vk::QueryPool queryPool)
    {
      // The size, then its availability
      std::array<uint64_t, 2> result {};
      const bool read = logicalDevice.getQueryPoolResults(queryPool, 0, 1, result);

      return read && result[1] != 0 ? result[0] : 0;
    }
  }

  Model::Model(const std::shared_ptr<LogicalDevice>& logicalDevice,
               const vk::CommandPool& commandPool,
               const char* path,
               const glm::vec3 rotation)
    : DeviceObject(logicalDevice, ResourceKind::model)
  {
    loadModel(path, glm::quat(glm::radians(rotation)));

    measureGeometry();

    createBuffers(logicalDevice, commandPool);
  }

  Model::Model(const std::shared_ptr<LogicalDevice>& logicalDevice,
               const vk::CommandPool& commandPool,
               const char* path,
               const glm::quat orientation)
    : DeviceObject(logicalDevice, ResourceKind::model)
  {
    loadModel(path, glm::normalize(orientation));

    measureGeometry();

    createBuffers(logicalDevice, commandPool);
  }

  Model::Model(const std::shared_ptr<LogicalDevice>& logicalDevice,
               const vk::CommandPool& commandPool,
               const std::span<const Vertex> vertices,
               const std::span<const uint32_t> indices)
    : DeviceObject(logicalDevice, ResourceKind::model)
  {
    if (vertices.empty())
    {
      throw std::invalid_argument("Model: no vertices");
    }

    if (indices.empty())
    {
      throw std::invalid_argument("Model: no indices");
    }

    if (indices.size() % 3 != 0)
    {
      throw std::invalid_argument("Model: index count is not a multiple of three");
    }

    for (const uint32_t index : indices)
    {
      if (index >= vertices.size())
      {
        throw std::invalid_argument("Model: index out of range");
      }
    }

    m_geometry = std::make_shared<const ModelGeometry>(ModelGeometry {
      .vertices = { vertices.begin(), vertices.end() },
      .indices = { indices.begin(), indices.end() }
    });

    measureGeometry();

    createBuffers(logicalDevice, commandPool);
  }

  Model::~Model()
  {
    if (m_logicalDevice)
    {
      dropLods();
    }
  }

  void Model::destroyVulkanObjects()
  {
    m_lodUpload.reset();
    m_lodBuffer.buffer.clear();
    m_lodBuffer.memory.clear();

    {
      // Moved out, so its members are destroyed in reverse order of declaration
      const Blas destroyed = std::move(m_blas);
    }

    // Each buffer before its memory
    m_indexBuffer.clear();
    m_indexBufferMemory.clear();
    m_vertexBuffer.clear();
    m_vertexBufferMemory.clear();
    m_vertexAddress = 0;
    m_indexAddress = 0;
  }

  void Model::loadModel(const char* path,
                        const glm::quat orientation)
  {
    ImportedModel imported = importModel(path, orientation);
    m_geometry = std::make_shared<const ModelGeometry>(ModelGeometry {
      .vertices = std::move(imported.vertices),
      .indices = std::move(imported.indices)
    });
    m_doubleSided = imported.doubleSided;
    m_alphaCutoff = imported.alphaCutoff;
  }

  void Model::measureGeometry()
  {
    m_bounds = AABB {};

    for (const Vertex& vertex : m_geometry->vertices)
    {
      m_bounds.expand(vertex.pos);
    }

    m_uvDensitySquared = leastUvDensitySquared<Vertex>(m_geometry->vertices, m_geometry->indices);
  }

  void Model::createBuffers(const std::shared_ptr<LogicalDevice>& logicalDevice,
                            const vk::CommandPool& commandPool)
  {
    const bool rayTracing = logicalDevice->getPhysicalDevice()->supportsRayTracing();

    createDeviceBuffers(logicalDevice, rayTracing);

    // The staging and scratch buffers are gone by the time the copy is allocated
    if (const vk::DeviceSize compactedSize = upload(logicalDevice, commandPool, rayTracing); compactedSize > 0)
    {
      compactBLAS(logicalDevice, commandPool, compactedSize);
    }
  }

  vk::DeviceSize Model::upload(const std::shared_ptr<LogicalDevice>& logicalDevice,
                               const vk::CommandPool& commandPool,
                               const bool rayTracing)
  {
    const vk::DeviceSize vertexBytes = m_geometry->vertices.size() * sizeof(Vertex);
    const vk::DeviceSize indexBytes = m_geometry->indices.size() * sizeof(uint32_t);

    PooledMemory stagingMemory;
    vk::raii::Buffer stagingBuffer = nullptr;
    Buffers::createBuffer(
      logicalDevice,
      vertexBytes + indexBytes,
      vk::BufferUsageFlagBits::eTransferSrc,
      vk::MemoryPropertyFlagBits::eHostVisible | vk::MemoryPropertyFlagBits::eHostCoherent,
      stagingBuffer,
      stagingMemory
    );

    Buffers::doMappedMemoryOperation(stagingMemory, [this, vertexBytes, indexBytes](void* mapped) {
      std::memcpy(mapped, m_geometry->vertices.data(), vertexBytes);
      std::memcpy(static_cast<std::byte*>(mapped) + vertexBytes, m_geometry->indices.data(), indexBytes);
    });

    if (rayTracing)
    {
      return uploadAndBuildBLAS(logicalDevice, commandPool, *stagingBuffer);
    }

    const auto commandBuffer = SingleUseCommandBuffer(logicalDevice, commandPool, logicalDevice->getGraphicsQueue());

    commandBuffer.record([this, &commandBuffer, &stagingBuffer] {
      recordUpload(commandBuffer, *stagingBuffer, false);
    });

    return 0;
  }

  void Model::createDeviceBuffers(const std::shared_ptr<LogicalDevice>& logicalDevice,
                                  const bool rayTracing)
  {
    const vk::BufferUsageFlags rayTracingUsage = rayTracing
      ? vk::BufferUsageFlagBits::eStorageBuffer | vk::BufferUsageFlagBits::eShaderDeviceAddress |
        vk::BufferUsageFlagBits::eAccelerationStructureBuildInputReadOnlyKHR
      : vk::BufferUsageFlags{};

    Buffers::createBuffer(
      logicalDevice,
      m_geometry->vertices.size() * sizeof(Vertex),
      vk::BufferUsageFlagBits::eTransferDst | vk::BufferUsageFlagBits::eVertexBuffer | rayTracingUsage,
      vk::MemoryPropertyFlagBits::eDeviceLocal,
      m_vertexBuffer,
      m_vertexBufferMemory
    );

    Buffers::createBuffer(
      logicalDevice,
      m_geometry->indices.size() * sizeof(uint32_t),
      vk::BufferUsageFlagBits::eTransferDst | vk::BufferUsageFlagBits::eIndexBuffer | rayTracingUsage,
      vk::MemoryPropertyFlagBits::eDeviceLocal,
      m_indexBuffer,
      m_indexBufferMemory
    );

    if (rayTracing)
    {
      m_vertexAddress = logicalDevice->getBufferDeviceAddress(*m_vertexBuffer);
      m_indexAddress = logicalDevice->getBufferDeviceAddress(*m_indexBuffer);
    }
  }

  void Model::recordUpload(const CommandBuffer& commandBuffer,
                           const vk::Buffer stagingBuffer,
                           const bool rayTracing) const
  {
    const vk::DeviceSize vertexBytes = m_geometry->vertices.size() * sizeof(Vertex);

    commandBuffer.copyBuffer(stagingBuffer, *m_vertexBuffer, vk::BufferCopy { .size = vertexBytes });
    commandBuffer.copyBuffer(stagingBuffer, *m_indexBuffer, vk::BufferCopy {
      .srcOffset = vertexBytes,
      .size = m_geometry->indices.size() * sizeof(uint32_t)
    });

    // Everything that reads the buffers, in this submission or a later one: draws, acceleration structure builds and the
    // hit shading, in the ray tracing pipeline or in compute
    vk::PipelineStageFlags2 dstStages = vk::PipelineStageFlagBits2::eVertexInput;
    vk::AccessFlags2 dstAccess = vk::AccessFlagBits2::eVertexAttributeRead | vk::AccessFlagBits2::eIndexRead;

    if (rayTracing)
    {
      dstStages |= vk::PipelineStageFlagBits2::eAccelerationStructureBuildKHR |
                   vk::PipelineStageFlagBits2::eRayTracingShaderKHR |
                   vk::PipelineStageFlagBits2::eComputeShader;
      dstAccess |= vk::AccessFlagBits2::eShaderRead;
    }

    const vk::MemoryBarrier2 barrier {
      .srcStageMask = vk::PipelineStageFlagBits2::eCopy,
      .srcAccessMask = vk::AccessFlagBits2::eTransferWrite,
      .dstStageMask = dstStages,
      .dstAccessMask = dstAccess
    };

    commandBuffer.pipelineBarrier({ .memoryBarrierCount = 1, .pMemoryBarriers = &barrier });
  }

  vk::AccelerationStructureGeometryTrianglesDataKHR Model::getTriangles() const
  {
    return {
      .vertexFormat = vk::Format::eR32G32B32Sfloat,
      .vertexData = m_vertexAddress,
      .vertexStride = sizeof(Vertex),
      .maxVertex = static_cast<uint32_t>(m_geometry->vertices.size() - 1),
      .indexType = vk::IndexType::eUint32,
      .indexData = m_indexAddress
    };
  }

  Model::Blas Model::createBLAS(const std::shared_ptr<LogicalDevice>& logicalDevice,
                                const vk::DeviceSize size,
                                const MemoryRecovery recovery)
  {
    Blas blas;

    Buffers::createBuffer(
      logicalDevice,
      size,
      vk::BufferUsageFlagBits::eAccelerationStructureStorageKHR | vk::BufferUsageFlagBits::eShaderDeviceAddress,
      vk::MemoryPropertyFlagBits::eDeviceLocal,
      blas.buffer,
      blas.memory,
      recovery
    );

    blas.handle = logicalDevice->createAccelerationStructure({
      .buffer = *blas.buffer,
      .size = size,
      .type = vk::AccelerationStructureTypeKHR::eBottomLevel
    });

    return blas;
  }

  vk::DeviceSize Model::uploadAndBuildBLAS(const std::shared_ptr<LogicalDevice>& logicalDevice,
                                           const vk::CommandPool& commandPool,
                                           const vk::Buffer stagingBuffer)
  {
    const vk::AccelerationStructureGeometryKHR geometry {
      .geometryType = vk::GeometryTypeKHR::eTriangles,
      .geometry = getTriangles(),
      .flags = vk::GeometryFlagBitsKHR::eOpaque
    };

    vk::AccelerationStructureBuildGeometryInfoKHR buildGeometryInfo {
      .type = vk::AccelerationStructureTypeKHR::eBottomLevel,
      .flags = vk::BuildAccelerationStructureFlagBitsKHR::ePreferFastTrace |
               vk::BuildAccelerationStructureFlagBitsKHR::eAllowCompaction,
      .geometryCount = 1,
      .pGeometries = &geometry
    };

    const vk::AccelerationStructureBuildRangeInfoKHR buildRangeInfo {
      .primitiveCount = static_cast<uint32_t>(m_geometry->indices.size() / 3)
    };

    const auto buildSizesInfo = logicalDevice->getAccelerationStructureBuildSizes(buildGeometryInfo,
                                                                                 buildRangeInfo.primitiveCount);

    m_blas = createBLAS(logicalDevice, buildSizesInfo.accelerationStructureSize, MemoryRecovery::reclaim);

    const ScratchBuffer scratch = createScratchBuffer(logicalDevice, buildSizesInfo.buildScratchSize);

    buildGeometryInfo.dstAccelerationStructure = *m_blas.handle;
    buildGeometryInfo.scratchData.deviceAddress = logicalDevice->getBufferDeviceAddress(*scratch.buffer);

    const vk::raii::QueryPool compactedSizeQuery = logicalDevice->createQueryPool({
      .queryType = vk::QueryType::eAccelerationStructureCompactedSizeKHR,
      .queryCount = 1
    });

    const auto commandBuffer = SingleUseCommandBuffer(logicalDevice, commandPool, logicalDevice->getGraphicsQueue());

    commandBuffer.record([&] {
      recordUpload(commandBuffer, stagingBuffer, true);

      commandBuffer.buildAccelerationStructure(buildGeometryInfo, &buildRangeInfo);
      recordBlasBarrier(commandBuffer);

      commandBuffer.writeCompactedSize(*m_blas.handle, *compactedSizeQuery, 0);
    });

    return readCompactedSize(*logicalDevice, *compactedSizeQuery);
  }

  void Model::compactBLAS(const std::shared_ptr<LogicalDevice>& logicalDevice,
                          const vk::CommandPool& commandPool,
                          const vk::DeviceSize size)
  {
    if (size + s_minCompactionSaving > m_blas.buffer.getMemoryRequirements().size)
    {
      return;
    }

    try
    {
      // The one that was built works as well, only larger, so this is not worth a wait for the GPU
      Blas compacted = createBLAS(logicalDevice, size, MemoryRecovery::none);

      const auto commandBuffer = SingleUseCommandBuffer(logicalDevice, commandPool, logicalDevice->getGraphicsQueue());

      commandBuffer.record([&] {
        commandBuffer.copyAccelerationStructure({
          .src = *m_blas.handle,
          .dst = *compacted.handle,
          .mode = vk::CopyAccelerationStructureModeKHR::eCompact
        });

        recordBlasBarrier(commandBuffer);
      });

      // The queue is idle and no frame has used the original, which goes with this scope
      std::swap(m_blas, compacted);
    }
    catch (const vk::SystemError& error)
    {
      if (!isOutOfMemory(error))
      {
        throw;
      }
    }
  }

  void Model::draw(const std::shared_ptr<CommandBuffer>& commandBuffer,
                   const uint32_t firstInstance,
                   const uint32_t instanceCount,
                   const uint32_t level) const
  {
    constexpr vk::DeviceSize offsets = 0;
    commandBuffer->bindVertexBuffers(0, { m_vertexBuffer }, offsets);

    if (level == 0)
    {
      commandBuffer->bindIndexBuffer(*m_indexBuffer, 0, vk::IndexType::eUint32);
      commandBuffer->drawIndexed(static_cast<uint32_t>(m_geometry->indices.size()), instanceCount, 0, 0, firstInstance);

      return;
    }

    const ModelLod& lod = m_lods[level - 1];

    commandBuffer->bindIndexBuffer(*m_lodBuffer.buffer, 0, vk::IndexType::eUint32);
    commandBuffer->drawIndexed(lod.indexCount, instanceCount, lod.firstIndex, 0, firstInstance);
  }

  const std::shared_ptr<const ModelGeometry>& Model::getGeometry() const
  {
    return m_geometry;
  }

  uint32_t Model::getLodCount() const
  {
    return static_cast<uint32_t>(getLodErrorsSquared().size());
  }

  std::span<const float> Model::getLodErrorsSquared() const
  {
    return m_lodUpload && m_lodUpload->ready ? std::span<const float>(m_lodErrorsSquared) : std::span<const float>();
  }

  float Model::getLodError(const uint32_t level) const
  {
    return level == 0 ? 0.0f : m_lods[level - 1].error;
  }

  bool Model::uploadLods(const ModelLods& lods,
                         const size_t first,
                         const size_t count,
                         UploadQueue& uploadQueue)
  {
    requireActive("Model::uploadLods");

    try
    {
      if (first == 0)
      {
        createLodBuffer(lods);
      }

      enqueueLodIndices(lods, first, count, uploadQueue);
    }
    catch (const vk::SystemError& error)
    {
      if (!isOutOfMemory(error))
      {
        throw;
      }

      // The model draws whole, as it did
      dropLods();

      return false;
    }

    return true;
  }

  void Model::createLodBuffer(const ModelLods& lods)
  {
    // Set first, so that dropLods clears what a failure leaves
    m_lodUpload = std::make_shared<UploadState>();

    Buffers::createBuffer(
      m_logicalDevice,
      lods.indices.size() * sizeof(uint32_t),
      vk::BufferUsageFlagBits::eTransferDst | vk::BufferUsageFlagBits::eIndexBuffer,
      vk::MemoryPropertyFlagBits::eDeviceLocal,
      m_lodBuffer.buffer,
      m_lodBuffer.memory,
      MemoryRecovery::none
    );

    m_lods = lods.levels;

    for (const ModelLod& lod : m_lods)
    {
      m_lodErrorsSquared.push_back(lod.error * lod.error);
    }
  }

  void Model::enqueueLodIndices(const ModelLods& lods,
                                const size_t first,
                                const size_t count,
                                UploadQueue& uploadQueue) const
  {
    const vk::DeviceSize size = count * sizeof(uint32_t);
    UploadRequest request = uploadQueue.createRequest(m_lodUpload, size, MemoryRecovery::none);

    request.write(0, lods.indices.data() + first, size);
    request.copies.push_back({
      .destination = *m_lodBuffer.buffer,
      .destinationOffset = first * sizeof(uint32_t),
      .size = size
    });
    request.completes = first + count == lods.indices.size();

    uploadQueue.enqueue(std::move(request));
  }

  void Model::dropLods()
  {
    if (!m_lodUpload)
    {
      return;
    }

    // The queue drops the requests of an owner that is gone
    m_lodUpload.reset();
    m_logicalDevice->retireHandles(std::move(m_lodBuffer));
    m_lods.clear();
    m_lodErrorsSquared.clear();
  }

  vk::AccelerationStructureKHR Model::getBLAS() const
  {
    return *m_blas.handle;
  }

  vk::DeviceAddress Model::getVertexBufferAddress() const
  {
    return m_vertexAddress;
  }

  vk::DeviceAddress Model::getIndexBufferAddress() const
  {
    return m_indexAddress;
  }

  const std::vector<Vertex>& Model::getVertices() const
  {
    return m_geometry->vertices;
  }

  const std::vector<uint32_t>& Model::getIndices() const
  {
    return m_geometry->indices;
  }

  bool Model::isDoubleSided() const
  {
    return m_doubleSided;
  }

  float Model::getAlphaCutoff() const
  {
    return m_alphaCutoff;
  }

  const AABB& Model::getBounds() const
  {
    return m_bounds;
  }

  float Model::getUvDensitySquared() const
  {
    return m_uvDensitySquared;
  }
} // namespace vke