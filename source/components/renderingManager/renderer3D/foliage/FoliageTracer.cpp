#include "FoliageTracer.h"
#include "components/commandBuffer/CommandBuffer.h"
#include "components/assets/textures/Texture2D.h"
#include "components/logicalDevice/LogicalDevice.h"
#include "components/pipelines/GraphicsPipeline.h"
#include "components/pipelines/implementations/foliage/SwordfernPipeline.h"
#include "components/pipelines/pipelineManager/PipelineManager.h"
#include "utilities/Buffers.h"
#include <algorithm>
#include <bit>
#include <utility>

namespace vke {

  namespace {
    // Smallest buffer, in bytes, so a scene that grows a little at a time doesn't reallocate every frame at first
    constexpr vk::DeviceSize s_minimumBufferSize = 64 * 1024;

    vk::DeviceSize growSize(const vk::DeviceSize size)
    {
      return std::bit_ceil(std::max(size, s_minimumBufferSize));
    }
  }

  FoliageTracer::FoliageTracer(std::shared_ptr<LogicalDevice> logicalDevice)
    : m_logicalDevice(std::move(logicalDevice))
  {
    m_frameResources.resize(m_logicalDevice->getMaxFramesInFlight());
  }

  bool FoliageTracer::record(const RenderInfo* renderInfo,
                             const PipelineManager& pipelineManager,
                             const FoliageSubmissions& submissions)
  {
    const uint32_t vertexTotal = layoutGeometries(pipelineManager, submissions);

    if (m_geometries.empty())
    {
      return false;
    }

    auto& frame = m_frameResources[renderInfo->currentFrame];

    reserveBuffer(
      frame.vertices,
      vertexTotal * sizeof(FoliageVertex),
      vk::BufferUsageFlagBits::eStorageBuffer | vk::BufferUsageFlagBits::eShaderDeviceAddress |
      vk::BufferUsageFlagBits::eAccelerationStructureBuildInputReadOnlyKHR
    );

    recordGenerators(renderInfo, pipelineManager, submissions, frame.vertices.address);

    recordGeneratedVerticesBarrier(renderInfo);

    recordBLASBuild(renderInfo, frame);

    recordBLASBuiltBarrier(renderInfo);

    return true;
  }

  vk::AccelerationStructureKHR FoliageTracer::getBLAS(const uint32_t currentFrame) const
  {
    return *m_frameResources[currentFrame].blas;
  }

  vk::DeviceAddress FoliageTracer::getVertexAddress(const uint32_t currentFrame) const
  {
    return m_frameResources[currentFrame].vertices.address;
  }

  const std::vector<TracedFoliageGeometry>& FoliageTracer::getGeometries() const
  {
    return m_geometries;
  }

  uint32_t FoliageTracer::layoutGeometries(const PipelineManager& pipelineManager,
                                           const FoliageSubmissions& submissions)
  {
    m_geometries.clear();
    m_swordfernRanges.clear();

    uint32_t vertexTotal = 0;

    const Texture* swordfernTexture = pipelineManager.getSwordfernPipeline().getTexture().get();

    for (const Swordfern& fern : submissions.swordferns)
    {
      FoliageGeometryRange range;

      if (appendFoliageGeometry(range, vertexTotal, swordfern::tracedVertexCount(fern)))
      {
        m_geometries.push_back({ range, swordfernTexture });
      }

      // Kept for empty ferns too, so the ranges pair with the ferns by index
      m_swordfernRanges.push_back(range);
    }

    return vertexTotal;
  }

  void FoliageTracer::recordGenerators(const RenderInfo* renderInfo,
                                       const PipelineManager& pipelineManager,
                                       const FoliageSubmissions& submissions,
                                       const vk::DeviceAddress vertices) const
  {
    pipelineManager.getSwordfernPipeline().generate(renderInfo->commandBuffer, submissions.swordferns,
                                                    m_swordfernRanges, submissions.time, vertices);
  }

  void FoliageTracer::recordBLASBuild(const RenderInfo* renderInfo,
                                      FrameResources& frame)
  {
    fillBuildGeometries(frame.vertices.address);

    // Rebuilt every frame, as the foliage moves, so it is built for speed over trace quality
    vk::AccelerationStructureBuildGeometryInfoKHR buildGeometryInfo {
      .type = vk::AccelerationStructureTypeKHR::eBottomLevel,
      .flags = vk::BuildAccelerationStructureFlagBitsKHR::ePreferFastBuild,
      .mode = vk::BuildAccelerationStructureModeKHR::eBuild,
      .geometryCount = static_cast<uint32_t>(m_buildGeometries.size()),
      .pGeometries = m_buildGeometries.data()
    };

    const vk::AccelerationStructureBuildSizesInfoKHR buildSizesInfo = m_logicalDevice->getAccelerationStructureBuildSizes(
      buildGeometryInfo, m_primitiveCounts);

    reserveBLAS(frame, buildSizesInfo.accelerationStructureSize);

    reserveBuffer(
      frame.scratch,
      buildSizesInfo.buildScratchSize,
      vk::BufferUsageFlagBits::eStorageBuffer | vk::BufferUsageFlagBits::eShaderDeviceAddress
    );

    buildGeometryInfo.dstAccelerationStructure = *frame.blas;
    buildGeometryInfo.scratchData.deviceAddress = frame.scratch.address;

    renderInfo->commandBuffer->buildAccelerationStructure(buildGeometryInfo, m_buildRanges.data());
  }

  void FoliageTracer::fillBuildGeometries(const vk::DeviceAddress vertices)
  {
    m_buildGeometries.clear();
    m_buildRanges.clear();
    m_primitiveCounts.clear();

    for (const TracedFoliageGeometry& traced : m_geometries)
    {
      const FoliageGeometryRange& range = traced.range;

      vk::AccelerationStructureGeometryTrianglesDataKHR trianglesData {};
      trianglesData.vertexFormat = vk::Format::eR32G32B32Sfloat;
      trianglesData.vertexData.deviceAddress = vertices + range.firstVertex * sizeof(FoliageVertex);
      trianglesData.vertexStride = sizeof(FoliageVertex);
      trianglesData.maxVertex = range.vertexCount - 1;
      trianglesData.indexType = vk::IndexType::eNoneKHR;

      // Not opaque: the foliage any hit shader cuts out the leaves' clear texels
      vk::AccelerationStructureGeometryKHR geometry {};
      geometry.geometryType = vk::GeometryTypeKHR::eTriangles;
      geometry.geometry.triangles = trianglesData;

      m_buildGeometries.push_back(geometry);
      m_primitiveCounts.push_back(range.vertexCount / 3);
      m_buildRanges.push_back({ .primitiveCount = range.vertexCount / 3 });
    }
  }

  void FoliageTracer::reserveBLAS(FrameResources& frame,
                                  const vk::DeviceSize size) const
  {
    if (size <= frame.blasBuffer.size && *frame.blas)
    {
      return;
    }

    // Retired rather than destroyed, so nothing here depends on which frames could still be using it
    struct RetiredBLAS {
      DeviceBuffer buffer;
      // Declared last so it is destroyed before the buffer backing it
      vk::raii::AccelerationStructureKHR blas = nullptr;
    };

    if (*frame.blas)
    {
      m_logicalDevice->retireHandles(RetiredBLAS { .buffer = std::move(frame.blasBuffer), .blas = std::move(frame.blas) });
    }

    frame.blas = nullptr;
    // Still here when creating the structure for it threw; the buffer goes before its memory is returned
    frame.blasBuffer.buffer.clear();
    frame.blasBuffer = {};

    reserveBuffer(
      frame.blasBuffer,
      size,
      vk::BufferUsageFlagBits::eAccelerationStructureStorageKHR | vk::BufferUsageFlagBits::eShaderDeviceAddress
    );

    // Sized for the whole buffer, so later builds that need no more than it reuse it
    frame.blas = m_logicalDevice->createAccelerationStructure({
      .buffer = *frame.blasBuffer.buffer,
      .size = frame.blasBuffer.size,
      .type = vk::AccelerationStructureTypeKHR::eBottomLevel
    });
  }

  void FoliageTracer::reserveBuffer(DeviceBuffer& buffer,
                                    const vk::DeviceSize size,
                                    const vk::BufferUsageFlags usage) const
  {
    if (size <= buffer.size)
    {
      return;
    }

    if (*buffer.buffer)
    {
      m_logicalDevice->retireHandles(std::move(buffer));
    }

    buffer = {};

    const vk::DeviceSize capacity = growSize(size);

    Buffers::createBuffer(
      m_logicalDevice,
      capacity,
      usage,
      vk::MemoryPropertyFlagBits::eDeviceLocal,
      buffer.buffer,
      buffer.memory
    );

    buffer.size = capacity;
    buffer.address = m_logicalDevice->getBufferDeviceAddress(*buffer.buffer);
  }

  void FoliageTracer::recordGeneratedVerticesBarrier(const RenderInfo* renderInfo)
  {
    // The BLAS build reads the generated vertices, and the trace (foliage hit shaders or ray query shading) reads them
    // again
    constexpr vk::MemoryBarrier2 memoryBarrier {
      .srcStageMask = vk::PipelineStageFlagBits2::eComputeShader,
      .srcAccessMask = vk::AccessFlagBits2::eShaderStorageWrite,
      .dstStageMask = vk::PipelineStageFlagBits2::eAccelerationStructureBuildKHR |
                      vk::PipelineStageFlagBits2::eRayTracingShaderKHR |
                      vk::PipelineStageFlagBits2::eComputeShader,
      .dstAccessMask = vk::AccessFlagBits2::eShaderRead | vk::AccessFlagBits2::eShaderStorageRead
    };

    const vk::DependencyInfo dependencyInfo {
      .memoryBarrierCount = 1,
      .pMemoryBarriers = &memoryBarrier
    };

    renderInfo->commandBuffer->pipelineBarrier(dependencyInfo);
  }

  void FoliageTracer::recordBLASBuiltBarrier(const RenderInfo* renderInfo)
  {
    // The TLAS build that follows reads this BLAS; the ray tracer's own barrier then orders both before the trace
    constexpr vk::MemoryBarrier2 memoryBarrier {
      .srcStageMask = vk::PipelineStageFlagBits2::eAccelerationStructureBuildKHR,
      .srcAccessMask = vk::AccessFlagBits2::eAccelerationStructureWriteKHR,
      .dstStageMask = vk::PipelineStageFlagBits2::eAccelerationStructureBuildKHR,
      .dstAccessMask = vk::AccessFlagBits2::eAccelerationStructureReadKHR
    };

    const vk::DependencyInfo dependencyInfo {
      .memoryBarrierCount = 1,
      .pMemoryBarriers = &memoryBarrier
    };

    renderInfo->commandBuffer->pipelineBarrier(dependencyInfo);
  }

} // namespace vke
