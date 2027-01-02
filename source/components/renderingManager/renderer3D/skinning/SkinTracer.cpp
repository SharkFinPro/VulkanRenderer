#include "SkinTracer.h"
#include "components/assets/objects/Model.h"
#include "components/assets/objects/ModelBuffers.h"
#include "components/assets/objects/RenderObject.h"
#include "components/assets/objects/RiggedObject.h"
#include "components/assets/objects/SkinGeometry.h"
#include "components/commandBuffer/CommandBuffer.h"
#include "components/logicalDevice/LogicalDevice.h"
#include "components/profiler/Profiler.h"
#include "utilities/Buffers.h"
#include <algorithm>
#include <utility>

namespace vke {

  SkinTracer::SkinTracer(std::shared_ptr<LogicalDevice> logicalDevice)
    : m_logicalDevice(std::move(logicalDevice))
  {}

  void SkinTracer::record(const CommandBuffer& commandBuffer,
                          const std::span<const std::shared_ptr<RiggedObject>> rigs)
  {
    // May run out of memory, and then the rigs are still outdated
    const size_t outdated = reserve(rigs);

    if (outdated == 0)
    {
      return;
    }

    const GpuProfileScope scope(commandBuffer, "Skinned BLAS");

    ScratchBatches batches(m_scratch.size);
    size_t rebuilds = BlasRefits::rebuildsPerFrame(outdated);

    for (const std::shared_ptr<RiggedObject>& rig : rigs)
    {
      const BlasRefits::Action action = rig->m_skin ? rig->m_blasRefits.update(rebuilds) : BlasRefits::Action::none;

      if (action == BlasRefits::Action::none)
      {
        continue;
      }

      const RefitBlasSizes& sizes = rig->m_skin->getBlasSizes(rig->getSkinLevel());
      const ScratchBatches::Place place = batches.place(action == BlasRefits::Action::build ? sizes.buildScratch
                                                                                            : sizes.refitScratch);

      if (place.startsBatch)
      {
        recordBatch(commandBuffer);
      }

      addBuild(*rig->m_parts.back()->getModel(), action, m_scratch.address + place.offset);
    }

    recordBatch(commandBuffer);

    // For the top level structure; the ray tracer's own barrier then orders both before the traces
    constexpr vk::MemoryBarrier2 barrier {
      .srcStageMask = vk::PipelineStageFlagBits2::eAccelerationStructureBuildKHR,
      .srcAccessMask = vk::AccessFlagBits2::eAccelerationStructureWriteKHR,
      .dstStageMask = vk::PipelineStageFlagBits2::eAccelerationStructureBuildKHR,
      .dstAccessMask = vk::AccessFlagBits2::eAccelerationStructureReadKHR
    };

    commandBuffer.pipelineBarrier({ .memoryBarrierCount = 1, .pMemoryBarriers = &barrier });
  }

  size_t SkinTracer::reserve(const std::span<const std::shared_ptr<RiggedObject>> rigs)
  {
    size_t count = 0;
    size_t total = 0;
    size_t largest = 0;

    for (const std::shared_ptr<RiggedObject>& rig : rigs)
    {
      if (rig->m_skin && rig->m_blasRefits.isOutdated())
      {
        const RefitBlasSizes& sizes = rig->m_skin->getBlasSizes(rig->getSkinLevel());
        const size_t scratch = ScratchBatches::align(std::max(sizes.buildScratch, sizes.refitScratch));
        ++count;
        total += scratch;
        largest = std::max(largest, scratch);
      }
    }

    m_geometries.reserve(count);
    m_ranges.reserve(count);
    m_builds.reserve(count);
    m_rangePointers.reserve(count);

    if (count > 0)
    {
      reserveScratch(ScratchBatches::capacityFor(total, largest));
    }

    return count;
  }

  void SkinTracer::reserveScratch(const size_t size)
  {
    if (size <= m_scratch.size)
    {
      return;
    }

    if (*m_scratch.buffer)
    {
      m_logicalDevice->retireHandles(std::move(m_scratch));
    }

    m_scratch = {};

    Scratch scratch;
    Buffers::createBuffer(
      m_logicalDevice,
      size,
      vk::BufferUsageFlagBits::eStorageBuffer | vk::BufferUsageFlagBits::eShaderDeviceAddress,
      vk::MemoryPropertyFlagBits::eDeviceLocal,
      scratch.buffer,
      scratch.memory
    );

    scratch.size = size;
    scratch.address = m_logicalDevice->getBufferDeviceAddress(*scratch.buffer);
    m_scratch = std::move(scratch);
  }

  void SkinTracer::addBuild(const Model& model,
                            const BlasRefits::Action action,
                            const vk::DeviceAddress scratch)
  {
    const bool refits = action == BlasRefits::Action::refit;

    m_geometries.push_back({
      .geometryType = vk::GeometryTypeKHR::eTriangles,
      .geometry = model.getTriangles(),
      .flags = vk::GeometryFlagBitsKHR::eOpaque
    });
    m_ranges.push_back({ .primitiveCount = model.getTracedTriangleCount() });
    m_rangePointers.push_back(&m_ranges.back());

    vk::AccelerationStructureBuildGeometryInfoKHR build {
      .type = vk::AccelerationStructureTypeKHR::eBottomLevel,
      .flags = s_refitBlasFlags,
      .mode = refits ? vk::BuildAccelerationStructureModeKHR::eUpdate : vk::BuildAccelerationStructureModeKHR::eBuild,
      .srcAccelerationStructure = refits ? model.getBLAS() : vk::AccelerationStructureKHR {},
      .dstAccelerationStructure = model.getBLAS(),
      .geometryCount = 1,
      .pGeometries = &m_geometries.back()
    };
    build.scratchData.deviceAddress = scratch;

    m_builds.push_back(build);
  }

  void SkinTracer::recordBatch(const CommandBuffer& commandBuffer)
  {
    // What earlier frames traced of the structures is done on this queue before they are written in place, and so are
    // the builds that used the same scratch memory
    constexpr vk::MemoryBarrier2 barrier {
      .srcStageMask = vk::PipelineStageFlagBits2::eAccelerationStructureBuildKHR |
                      vk::PipelineStageFlagBits2::eRayTracingShaderKHR |
                      vk::PipelineStageFlagBits2::eComputeShader,
      .srcAccessMask = vk::AccessFlagBits2::eAccelerationStructureWriteKHR,
      .dstStageMask = vk::PipelineStageFlagBits2::eAccelerationStructureBuildKHR,
      .dstAccessMask = vk::AccessFlagBits2::eAccelerationStructureReadKHR |
                       vk::AccessFlagBits2::eAccelerationStructureWriteKHR
    };

    commandBuffer.pipelineBarrier({ .memoryBarrierCount = 1, .pMemoryBarriers = &barrier });
    commandBuffer.buildAccelerationStructures(m_builds, m_rangePointers);

    m_geometries.clear();
    m_ranges.clear();
    m_builds.clear();
    m_rangePointers.clear();
  }

} // namespace vke
