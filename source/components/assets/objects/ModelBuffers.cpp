#include "ModelBuffers.h"
#include "components/commandBuffer/CommandBuffer.h"
#include "components/commandBuffer/SingleUseCommandBuffer.h"
#include "components/logicalDevice/DeviceMemoryAllocator.h"
#include "components/logicalDevice/LogicalDevice.h"
#include "components/logicalDevice/MemorySuballocator.h"
#include "components/physicalDevice/PhysicalDevice.h"
#include "components/uploadQueue/UploadRequest.h"
#include "utilities/Buffers.h"
#include <array>
#include <cstring>
#include <utility>

namespace vke {

  namespace {

    // Compacting waits for a submission of its own, a stall a model created during play should not pay for less
    constexpr vk::DeviceSize s_minCompactionSaving = 64 * 1024;

    constexpr vk::BuildAccelerationStructureFlagsKHR s_compactedBlasFlags =
      vk::BuildAccelerationStructureFlagBitsKHR::ePreferFastTrace |
      vk::BuildAccelerationStructureFlagBitsKHR::eAllowCompaction;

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

    // Records the copies out of a buffer holding the vertices, then the indices
    void recordUpload(const CommandBuffer& commandBuffer,
                      const vk::Buffer stagingBuffer,
                      const ModelBuffers& buffers,
                      const ModelGeometryView& geometry)
    {
      commandBuffer.copyBuffer(stagingBuffer, *buffers.vertices, vk::BufferCopy {
        .size = geometry.vertices.size_bytes()
      });
      commandBuffer.copyBuffer(stagingBuffer, *buffers.indices, vk::BufferCopy {
        .srcOffset = geometry.vertices.size_bytes(),
        .size = geometry.indices.size_bytes()
      });

      // Everything that reads the buffers, in this submission or a later one: draws, acceleration structure builds and
      // the hit shading, in the ray tracing pipeline or in compute
      vk::PipelineStageFlags2 dstStages = vk::PipelineStageFlagBits2::eVertexInput;
      vk::AccessFlags2 dstAccess = vk::AccessFlagBits2::eVertexAttributeRead | vk::AccessFlagBits2::eIndexRead;

      if (buffers.vertexAddress != 0)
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

    vk::AccelerationStructureBuildSizesInfoKHR getBlasSizes(const LogicalDevice& logicalDevice,
                                                            const vk::AccelerationStructureGeometryTrianglesDataKHR& data,
                                                            const uint32_t triangleCount,
                                                            const vk::BuildAccelerationStructureFlagsKHR flags)
    {
      const vk::AccelerationStructureGeometryKHR triangles {
        .geometryType = vk::GeometryTypeKHR::eTriangles,
        .geometry = data,
        .flags = vk::GeometryFlagBitsKHR::eOpaque
      };

      const vk::AccelerationStructureBuildGeometryInfoKHR buildGeometryInfo {
        .type = vk::AccelerationStructureTypeKHR::eBottomLevel,
        .flags = flags,
        .geometryCount = 1,
        .pGeometries = &triangles
      };

      return logicalDevice.getAccelerationStructureBuildSizes(buildGeometryInfo, triangleCount);
    }

    ModelBlas createBlas(const std::shared_ptr<LogicalDevice>& logicalDevice,
                         const vk::DeviceSize size,
                         const MemoryRecovery recovery)
    {
      ModelBlas blas;

      Buffers::createBuffer(
        logicalDevice,
        size,
        vk::BufferUsageFlagBits::eAccelerationStructureStorageKHR | vk::BufferUsageFlagBits::eShaderDeviceAddress,
        vk::MemoryPropertyFlagBits::eDeviceLocal,
        blas.buffer,
        blas.memory,
        recovery,
        streamedMemoryGroup(size)
      );

      blas.handle = logicalDevice->createAccelerationStructure({
        .buffer = *blas.buffer,
        .size = size,
        .type = vk::AccelerationStructureTypeKHR::eBottomLevel
      });

      const vk::AccelerationStructureDeviceAddressInfoKHR addressInfo { .accelerationStructure = *blas.handle };
      blas.address = logicalDevice->getAccelerationStructureDeviceAddress(&addressInfo);

      return blas;
    }

    // Replaces the acceleration structure with a compacted copy where that is worth it, and waits for it
    void compactNow(const std::shared_ptr<LogicalDevice>& logicalDevice,
                    const vk::CommandPool commandPool,
                    ModelBlas& blas,
                    const vk::DeviceSize compactedSize)
    {
      std::optional<ModelBlas> compacted = createCompactedBlas(logicalDevice, blas, compactedSize);

      if (!compacted)
      {
        return;
      }

      const auto commandBuffer = SingleUseCommandBuffer(logicalDevice, commandPool, logicalDevice->getGraphicsQueue());

      commandBuffer.record([&] {
        commandBuffer.copyAccelerationStructure({
          .src = *blas.handle,
          .dst = *compacted->handle,
          .mode = vk::CopyAccelerationStructureModeKHR::eCompact
        });

        recordBlasBarrier(commandBuffer);
      });

      // The queue is idle and no frame has used the original, which goes with this scope
      std::swap(blas, *compacted);
    }

    // Returns the size the acceleration structure can be compacted to
    vk::DeviceSize uploadAndBuild(const std::shared_ptr<LogicalDevice>& logicalDevice,
                                  const vk::CommandPool commandPool,
                                  const vk::Buffer stagingBuffer,
                                  const ModelGeometryView& geometry,
                                  ModelBuffers& buffers,
                                  const MemoryRecovery recovery)
    {
      const UploadBlasBuild build = createModelBlas(logicalDevice, buffers, recovery);
      const vk::raii::QueryPool compactedSizeQuery = createCompactedSizeQuery(*logicalDevice);

      const vk::AccelerationStructureGeometryKHR triangles {
        .geometryType = vk::GeometryTypeKHR::eTriangles,
        .geometry = buffers.getTriangles(),
        .flags = vk::GeometryFlagBitsKHR::eOpaque
      };

      vk::AccelerationStructureBuildGeometryInfoKHR buildGeometryInfo {
        .type = vk::AccelerationStructureTypeKHR::eBottomLevel,
        .flags = s_compactedBlasFlags,
        .dstAccelerationStructure = build.destination,
        .geometryCount = 1,
        .pGeometries = &triangles
      };
      buildGeometryInfo.scratchData.deviceAddress = build.scratchAddress;

      const vk::AccelerationStructureBuildRangeInfoKHR buildRangeInfo {
        .primitiveCount = build.primitiveCount
      };

      const auto commandBuffer = SingleUseCommandBuffer(logicalDevice, commandPool, logicalDevice->getGraphicsQueue());

      commandBuffer.record([&] {
        recordUpload(commandBuffer, stagingBuffer, buffers, geometry);

        commandBuffer.buildAccelerationStructure(buildGeometryInfo, &buildRangeInfo);
        recordBlasBarrier(commandBuffer);

        commandBuffer.writeCompactedSize(*buffers.blas.handle, *compactedSizeQuery, 0);
      });

      return readCompactedSize(*logicalDevice, *compactedSizeQuery);
    }

    // The staging and scratch buffers are gone when it returns. The size an acceleration structure can be compacted to,
    // 0 without one.
    vk::DeviceSize fillBuffers(const std::shared_ptr<LogicalDevice>& logicalDevice,
                               const vk::CommandPool commandPool,
                               const ModelGeometryView& geometry,
                               ModelBuffers& buffers,
                               const MemoryRecovery recovery)
    {
      PooledMemory stagingMemory;
      vk::raii::Buffer stagingBuffer = nullptr;
      Buffers::createBuffer(
        logicalDevice,
        geometry.byteCount(),
        vk::BufferUsageFlagBits::eTransferSrc,
        vk::MemoryPropertyFlagBits::eHostVisible | vk::MemoryPropertyFlagBits::eHostCoherent,
        stagingBuffer,
        stagingMemory,
        recovery
      );

      Buffers::doMappedMemoryOperation(stagingMemory, [&geometry](void* mapped) {
        std::memcpy(mapped, geometry.vertices.data(), geometry.vertices.size_bytes());
        std::memcpy(static_cast<std::byte*>(mapped) + geometry.vertices.size_bytes(), geometry.indices.data(),
                    geometry.indices.size_bytes());
      });

      if (buffers.vertexAddress != 0)
      {
        return uploadAndBuild(logicalDevice, commandPool, *stagingBuffer, geometry, buffers, recovery);
      }

      const auto commandBuffer = SingleUseCommandBuffer(logicalDevice, commandPool, logicalDevice->getGraphicsQueue());

      commandBuffer.record([&] {
        recordUpload(commandBuffer, *stagingBuffer, buffers, geometry);
      });

      return 0;
    }

  } // namespace

  vk::DeviceSize ModelGeometryView::byteCount() const
  {
    return vertices.size_bytes() + indices.size_bytes();
  }

  uint64_t ModelBuffers::byteCount() const
  {
    return vertexMemory.getSize() + indexMemory.getSize() + lodMemory.getSize() + blas.memory.getSize();
  }

  vk::AccelerationStructureGeometryTrianglesDataKHR ModelBuffers::getTriangles() const
  {
    return {
      .vertexFormat = vk::Format::eR32G32B32Sfloat,
      .vertexData = vertexAddress,
      .vertexStride = sizeof(Vertex),
      .maxVertex = vertexCount - 1,
      .indexType = vk::IndexType::eUint32,
      .indexData = indexAddress
    };
  }

  ModelBuffers createModelBuffers(const std::shared_ptr<LogicalDevice>& logicalDevice,
                                  const ModelGeometryView& geometry,
                                  const MemoryRecovery recovery)
  {
    const bool rayTracing = logicalDevice->getPhysicalDevice()->supportsRayTracing();
    const vk::BufferUsageFlags rayTracingUsage = rayTracing
      ? vk::BufferUsageFlagBits::eStorageBuffer | vk::BufferUsageFlagBits::eShaderDeviceAddress |
        vk::BufferUsageFlagBits::eAccelerationStructureBuildInputReadOnlyKHR
      : vk::BufferUsageFlags{};

    ModelBuffers buffers;
    buffers.vertexCount = static_cast<uint32_t>(geometry.vertices.size());
    buffers.indexCount = geometry.indexCount;

    Buffers::createBuffer(
      logicalDevice,
      geometry.vertices.size_bytes(),
      vk::BufferUsageFlagBits::eTransferDst | vk::BufferUsageFlagBits::eVertexBuffer | rayTracingUsage,
      vk::MemoryPropertyFlagBits::eDeviceLocal,
      buffers.vertices,
      buffers.vertexMemory,
      recovery,
      streamedMemoryGroup(geometry.vertices.size_bytes())
    );

    Buffers::createBuffer(
      logicalDevice,
      geometry.indices.size_bytes(),
      vk::BufferUsageFlagBits::eTransferDst | vk::BufferUsageFlagBits::eIndexBuffer | rayTracingUsage,
      vk::MemoryPropertyFlagBits::eDeviceLocal,
      buffers.indices,
      buffers.indexMemory,
      recovery,
      streamedMemoryGroup(geometry.indices.size_bytes())
    );

    if (rayTracing)
    {
      buffers.vertexAddress = logicalDevice->getBufferDeviceAddress(*buffers.vertices);
      buffers.indexAddress = logicalDevice->getBufferDeviceAddress(*buffers.indices) +
                             geometry.firstIndex * sizeof(uint32_t);
    }

    return buffers;
  }

  BlasBuildBytes getBlasBuildBytes(const LogicalDevice& logicalDevice,
                                   const uint32_t vertexCount,
                                   const uint32_t triangleCount)
  {
    if (!logicalDevice.getPhysicalDevice()->supportsRayTracing())
    {
      return {};
    }

    // The addresses do not matter for the sizes
    ModelBuffers buffers;
    buffers.vertexCount = vertexCount;

    const auto sizes = getBlasSizes(logicalDevice, buffers.getTriangles(), triangleCount, s_compactedBlasFlags);

    return { .storage = sizes.accelerationStructureSize, .scratch = sizes.buildScratchSize };
  }

  RefitBlasSizes getRefitBlasSizes(const LogicalDevice& logicalDevice,
                                   const uint32_t vertexCount,
                                   const uint32_t triangleCount)
  {
    if (!logicalDevice.getPhysicalDevice()->supportsRayTracing())
    {
      return {};
    }

    // The addresses do not matter for the sizes
    ModelBuffers buffers;
    buffers.vertexCount = vertexCount;

    const auto sizes = getBlasSizes(logicalDevice, buffers.getTriangles(), triangleCount, s_refitBlasFlags);

    return {
      .storage = sizes.accelerationStructureSize,
      .buildScratch = sizes.buildScratchSize,
      .refitScratch = sizes.updateScratchSize
    };
  }

  ModelBlas createRefitBlas(const std::shared_ptr<LogicalDevice>& logicalDevice,
                            const RefitBlasSizes& sizes)
  {
    return createBlas(logicalDevice, sizes.storage, MemoryRecovery::reclaim);
  }

  UploadBlasBuild createModelBlas(const std::shared_ptr<LogicalDevice>& logicalDevice,
                                  ModelBuffers& buffers,
                                  const MemoryRecovery recovery)
  {
    const auto sizes = getBlasSizes(*logicalDevice, buffers.getTriangles(), buffers.indexCount / 3,
                                    s_compactedBlasFlags);

    buffers.blas = createBlas(logicalDevice, sizes.accelerationStructureSize, recovery);

    UploadBlasBuild build;
    build.vertexAddress = buffers.vertexAddress;
    build.vertexStride = sizeof(Vertex);
    build.maxVertex = buffers.vertexCount - 1;
    build.indexAddress = buffers.indexAddress;
    build.primitiveCount = buffers.indexCount / 3;
    build.destination = *buffers.blas.handle;

    Buffers::createBuffer(
      logicalDevice,
      sizes.buildScratchSize,
      vk::BufferUsageFlagBits::eStorageBuffer | vk::BufferUsageFlagBits::eShaderDeviceAddress,
      vk::MemoryPropertyFlagBits::eDeviceLocal,
      build.scratchBuffer,
      build.scratchMemory,
      recovery
    );

    build.scratchAddress = logicalDevice->getBufferDeviceAddress(*build.scratchBuffer);

    return build;
  }

  std::optional<ModelBlas> createCompactedBlas(const std::shared_ptr<LogicalDevice>& logicalDevice,
                                               const ModelBlas& built,
                                               const vk::DeviceSize compactedSize)
  {
    if (compactedSize == 0 || compactedSize + s_minCompactionSaving > built.buffer.getMemoryRequirements().size)
    {
      return std::nullopt;
    }

    try
    {
      // Not worth a wait for the GPU
      return createBlas(logicalDevice, compactedSize, MemoryRecovery::none);
    }
    catch (const vk::SystemError& error)
    {
      if (!isOutOfMemory(error))
      {
        throw;
      }
    }

    return std::nullopt;
  }

  vk::DeviceSize readCompactedSize(const LogicalDevice& logicalDevice,
                                   const vk::QueryPool queryPool)
  {
    // The size, then its availability
    std::array<uint64_t, 2> result {};
    const bool succeeded = logicalDevice.getQueryPoolResults(queryPool, 0, 1, result);

    return succeeded && result[1] != 0 ? result[0] : 0;
  }

  vk::raii::QueryPool createCompactedSizeQuery(const LogicalDevice& logicalDevice)
  {
    return logicalDevice.createQueryPool({
      .queryType = vk::QueryType::eAccelerationStructureCompactedSizeKHR,
      .queryCount = 1
    });
  }

  ModelBuffers uploadModel(const std::shared_ptr<LogicalDevice>& logicalDevice,
                           const vk::CommandPool commandPool,
                           const ModelGeometryView& geometry,
                           const MemoryRecovery recovery)
  {
    ModelBuffers buffers = createModelBuffers(logicalDevice, geometry, recovery);

    if (const vk::DeviceSize compactedSize = fillBuffers(logicalDevice, commandPool, geometry, buffers, recovery);
        compactedSize > 0)
    {
      compactNow(logicalDevice, commandPool, buffers.blas, compactedSize);
    }

    return buffers;
  }

} // namespace vke
