#include "UploadQueue.h"
#include "components/commandBuffer/CommandBuffer.h"
#include "components/logicalDevice/LogicalDevice.h"
#include "components/physicalDevice/PhysicalDevice.h"
#include <algorithm>
#include <utility>

namespace vke {

  UploadQueue::UploadQueue(std::shared_ptr<LogicalDevice> logicalDevice,
                           const vk::DeviceSize bytesPerFrame)
    : DeviceObject(std::move(logicalDevice)),
      m_bytesPerFrame(bytesPerFrame)
  {
  }

  UploadRequest UploadQueue::createRequest(std::weak_ptr<UploadState> owner,
                                           const vk::DeviceSize stagingSize,
                                           const MemoryRecovery recovery) const
  {
    requireActive("UploadQueue::createRequest");

    return createUploadRequest(m_logicalDevice, std::move(owner), stagingSize, recovery);
  }

  void UploadQueue::enqueue(UploadRequest request)
  {
    const vk::DeviceSize bytes = request.stagingSize;

    m_schedule.push(std::move(request), bytes);
  }

  void UploadQueue::beginFrame()
  {
    // Swapped rather than copied so neither vector reallocates in steady state.
    m_recordedLastFrame.swap(m_recordedThisFrame);
    m_recordedThisFrame.clear();

    for (const auto& weakState : m_recordedLastFrame)
    {
      if (const auto state = weakState.lock())
      {
        state->ready = true;
      }
    }

    m_recordedLastFrame.clear();
  }

  void UploadQueue::record(const CommandBuffer& commandBuffer)
  {
    if (m_schedule.empty())
    {
      return;
    }

    m_schedule.take(m_bytesPerFrame, [this](UploadRequest&& request) {
      m_recording.push_back(std::move(request));
    });

    dropOrphans();

    const bool rayTracing = m_logicalDevice->getPhysicalDevice()->supportsRayTracing();

    m_recorder.record(commandBuffer, m_recording, rayTracing);

    if (std::ranges::any_of(m_recording, [](const UploadRequest& request) { return request.blas.has_value(); }))
    {
      recordBlasBuilds(commandBuffer);
    }

    retireRecorded();
  }

  void UploadQueue::dropOrphans()
  {
    for (UploadRequest& request : m_recording)
    {
      if (request.owner.expired())
      {
        // Never seen by the GPU, so it is destroyed with the request instead of being retired
        request.drop();
      }
      else if (request.completes)
      {
        m_recordedThisFrame.push_back(request.owner);
      }
    }
  }

  void UploadQueue::destroyVulkanObjects()
  {
    clear();
  }

  void UploadQueue::clear()
  {
    m_schedule.clear();
    m_recording.clear();
    m_recordedThisFrame.clear();
    m_recordedLastFrame.clear();
  }

  void UploadQueue::setBytesPerFrame(const vk::DeviceSize bytesPerFrame)
  {
    m_bytesPerFrame = bytesPerFrame;
  }

  vk::DeviceSize UploadQueue::getBytesPerFrame() const
  {
    return m_bytesPerFrame;
  }

  size_t UploadQueue::getPendingCount() const
  {
    return m_schedule.size();
  }

  vk::DeviceSize UploadQueue::getPendingBytes() const
  {
    return m_schedule.pendingBytes();
  }

  void UploadQueue::recordBlasBuilds(const CommandBuffer& commandBuffer) const
  {
    for (const UploadRequest& request : m_recording)
    {
      if (!request.blas)
      {
        continue;
      }

      const UploadBlasBuild& build = *request.blas;

      vk::AccelerationStructureGeometryTrianglesDataKHR trianglesData {};
      trianglesData.vertexFormat = vk::Format::eR32G32B32Sfloat;
      trianglesData.vertexData.deviceAddress = build.vertexAddress;
      trianglesData.vertexStride = build.vertexStride;
      trianglesData.maxVertex = build.maxVertex;
      trianglesData.indexType = vk::IndexType::eUint32;
      trianglesData.indexData.deviceAddress = build.indexAddress;

      vk::AccelerationStructureGeometryKHR geometry {};
      geometry.geometryType = vk::GeometryTypeKHR::eTriangles;
      geometry.geometry.triangles = trianglesData;
      geometry.flags = vk::GeometryFlagBitsKHR::eOpaque;

      vk::AccelerationStructureBuildGeometryInfoKHR buildGeometryInfo {};
      buildGeometryInfo.type = vk::AccelerationStructureTypeKHR::eBottomLevel;
      buildGeometryInfo.flags = vk::BuildAccelerationStructureFlagBitsKHR::ePreferFastTrace;
      buildGeometryInfo.geometryCount = 1;
      buildGeometryInfo.pGeometries = &geometry;
      buildGeometryInfo.dstAccelerationStructure = build.destination;
      buildGeometryInfo.scratchData.deviceAddress = build.scratchAddress;

      const vk::AccelerationStructureBuildRangeInfoKHR buildRangeInfo {
        .primitiveCount = build.primitiveCount,
        .primitiveOffset = 0,
        .firstVertex = 0,
        .transformOffset = 0
      };

      commandBuffer.buildAccelerationStructure(buildGeometryInfo, &buildRangeInfo);
    }

    const vk::MemoryBarrier2 barrier {
      .srcStageMask = vk::PipelineStageFlagBits2::eAccelerationStructureBuildKHR,
      .srcAccessMask = vk::AccessFlagBits2::eAccelerationStructureWriteKHR,
      .dstStageMask = vk::PipelineStageFlagBits2::eAccelerationStructureBuildKHR |
                      vk::PipelineStageFlagBits2::eRayTracingShaderKHR |
                      vk::PipelineStageFlagBits2::eComputeShader,
      .dstAccessMask = vk::AccessFlagBits2::eAccelerationStructureReadKHR
    };

    const vk::DependencyInfo dependencyInfo {
      .memoryBarrierCount = 1,
      .pMemoryBarriers = &barrier
    };

    commandBuffer.pipelineBarrier(dependencyInfo);
  }

  void UploadQueue::retireRecorded()
  {
    for (UploadRequest& request : m_recording)
    {
      if (!request.hasWork())
      {
        continue;
      }

      RetiredRequest retired;
      retired.stagingMemory = std::move(request.stagingMemory);
      retired.stagingBuffer = std::move(request.stagingBuffer);

      if (request.blas)
      {
        retired.scratchMemory = std::move(request.blas->scratchMemory);
        retired.scratchBuffer = std::move(request.blas->scratchBuffer);
      }

      // The GPU reads these during this frame's submission.
      m_logicalDevice->retireHandles(std::move(retired));
    }

    m_recording.clear();
  }

} // namespace vke
