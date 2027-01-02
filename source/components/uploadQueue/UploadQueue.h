#ifndef VKE_UPLOADQUEUE_H
#define VKE_UPLOADQUEUE_H

#include "UploadRecorder.h"
#include "UploadRequest.h"
#include "utilities/UploadSchedule.h"
#include "components/logicalDevice/DeviceObject.h"
#include "components/logicalDevice/MemoryRecovery.h"
#include "components/logicalDevice/PooledMemory.h"
#include <vulkan/vulkan_raii.hpp>
#include <cstddef>
#include <memory>
#include <span>
#include <vector>

namespace vke {

  class CommandBuffer;
  class LogicalDevice;

  // Non-blocking uploads into device-local buffers and images. A request carries CPU data in a staging buffer and the
  // copies (and optional BLAS build) that move it; record() puts a frame's share of them at the start of the offscreen
  // command buffer, so creating a resource never waits on a queue. Frame thread only.
  class UploadQueue final : public DeviceObject {
  public:
    UploadQueue(std::shared_ptr<LogicalDevice> logicalDevice,
                vk::DeviceSize bytesPerFrame);

    // Allocates the host-visible staging buffer for a request owned by owner. Fill it with UploadRequest::write, add
    // the copies, then enqueue(). A size of 0, for one that only copies on the GPU, has no buffer. recovery is
    // MemoryRecovery::none for an upload the caller can do without.
    [[nodiscard]] UploadRequest createRequest(std::weak_ptr<UploadState> owner,
                                              vk::DeviceSize stagingSize,
                                              MemoryRecovery recovery = MemoryRecovery::reclaim) const;

    void enqueue(UploadRequest request);

    // Marks the owners of the requests submitted in the previous frame ready: those copies are ahead of every command
    // recorded from now on on the graphics queue, behind a barrier. Work on another queue (compute) is not ordered
    // after them. Called right after the frame scheduler's beginFrame.
    void beginFrame();

    // Records, oldest first, as many pending requests as the per-frame budget allows, then one barrier making the
    // copied data visible to vertex input, shaders and BLAS builds, then the BLAS compactions and builds
    // and a barrier after them.
    // Images have one more barrier for all of them, before the copies. Records nothing when nothing is pending. A frame
    // that skips the offscreen pass records nothing either, so uploads wait for the next one. What was recorded stays
    // pending until submitted(): without it, as when the frame was abandoned, the next call records the same again.
    void record(const CommandBuffer& commandBuffer);

    // Once the command buffer record() recorded into is submitted, in the same frame. Each recorded request's staging
    // and scratch buffers are retired through the deferred destruction queue.
    void submitted();

    // Drops pending requests without recording them. For teardown with an idle device.
    void clear();

    void setBytesPerFrame(vk::DeviceSize bytesPerFrame);

    [[nodiscard]] vk::DeviceSize getBytesPerFrame() const;

    [[nodiscard]] size_t getPendingCount() const;

    [[nodiscard]] vk::DeviceSize getPendingBytes() const;

  protected:
    // Drops the pending requests and their staging buffers.
    void destroyVulkanObjects() override;

  private:
    // Destroyed in reverse order: scratch before staging, each buffer before its memory.
    struct RetiredRequest {
      PooledMemory stagingMemory;
      vk::raii::Buffer stagingBuffer = nullptr;
      PooledMemory scratchMemory;
      vk::raii::Buffer scratchBuffer = nullptr;
    };

    vk::DeviceSize m_bytesPerFrame;

    UploadSchedule<UploadRequest> m_schedule;

    // Scratch reused every frame.
    UploadRecorder m_recorder;
    std::vector<std::weak_ptr<UploadState>> m_submittedThisFrame;
    std::vector<std::weak_ptr<UploadState>> m_submittedLastFrame;

    // Leaves the requests whose owner is gone nothing to record
    static void dropOrphans(std::span<UploadRequest> requests);

    // The compactions and builds of the requests, and a barrier after them
    static void recordBlasWork(const CommandBuffer& commandBuffer,
                               std::span<const UploadRequest> requests);

    static void recordBlasBuild(const CommandBuffer& commandBuffer,
                                const UploadBlasBuild& build);

    void retire(UploadRequest& request) const;
  };

} // namespace vke

#endif //VKE_UPLOADQUEUE_H
