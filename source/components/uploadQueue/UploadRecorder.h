#ifndef VKE_UPLOADRECORDER_H
#define VKE_UPLOADRECORDER_H

#include "UploadRequest.h"
#include <vulkan/vulkan_raii.hpp>
#include <memory>
#include <span>
#include <vector>

namespace vke {

  class CommandBuffer;
  class LogicalDevice;

  // Records the copies of upload requests with the layout transitions and barriers they need: one barrier before the
  // copies when there are images, and one after them, however many requests. BLAS builds are the UploadQueue's.
  class UploadRecorder {
  public:
    // The copied data is visible to every later command on the graphics queue
    void record(const CommandBuffer& commandBuffer,
                std::span<const UploadRequest> requests,
                bool rayTracing);

    // Records one request into a command buffer of its own and waits for it: for a resource that must be there when its
    // creation returns
    static void submitAndWait(const std::shared_ptr<LogicalDevice>& logicalDevice,
                              vk::CommandPool commandPool,
                              const UploadRequest& request);

  private:
    // Scratch reused every frame
    std::vector<vk::ImageMemoryBarrier2> m_imageBarriers;
    std::vector<vk::ImageCopy> m_keptCopies;

    void recordImagesBefore(const CommandBuffer& commandBuffer,
                            std::span<const UploadRequest> requests,
                            vk::PipelineStageFlags2 readers);

    void recordImageCopies(const CommandBuffer& commandBuffer,
                           const UploadRequest& request);

    void recordBarrierAfter(const CommandBuffer& commandBuffer,
                            std::span<const UploadRequest> requests,
                            vk::PipelineStageFlags2 readers);
  };

} // namespace vke

#endif //VKE_UPLOADRECORDER_H
