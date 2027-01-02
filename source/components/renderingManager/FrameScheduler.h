#ifndef VKE_FRAMESCHEDULER_H
#define VKE_FRAMESCHEDULER_H

#include "ImageAcquisition.h"
#include "components/logicalDevice/DeviceObject.h"
#include <vulkan/vulkan_raii.hpp>
#include <memory>
#include <vector>

namespace vke {

  class LogicalDevice;
  class Profiler;
  struct FrameProgress;

  // Owns the frame synchronization objects and the per-frame submit/present policy.
  //
  // GPU↔GPU ordering within a frame (compute → offscreen → swapchain) and CPU frame pacing are
  // both driven by a single timeline semaphore: each frame owns three monotonically increasing
  // values (FrameTimeline.h), one per submission. A frame that has no compute work skips the
  // compute submission and its value, and the later submissions do not wait for it. Binary
  // semaphores remain only where WSI requires them (image acquisition and presentation).
  class FrameScheduler final : public DeviceObject {
  public:
    FrameScheduler(std::shared_ptr<LogicalDevice> logicalDevice,
                   std::shared_ptr<Profiler> profiler);

    // Advances to the next frame, blocking until the GPU has fully finished the frame that
    // previously used this frame-in-flight slot. Must be called once per frame, before any
    // recording or submission for that frame. Also destroys the retired resources whose last frame has finished.
    void beginFrame();

    // Frame-in-flight index of the frame started by the latest beginFrame().
    [[nodiscard]] uint32_t getCurrentFrame() const;

    // At most once per frame, after beginFrame(); optional.
    void submitComputeCommandBuffer(vk::CommandBuffer commandBuffer);

    void submitOffscreenCommandBuffer(vk::CommandBuffer commandBuffer) const;

    void submitSwapchainCommandBuffer(uint32_t imageIndex,
                                      vk::CommandBuffer commandBuffer);

    // Ends a frame that has no swapchain pass (the main window is minimized) in place of
    // submitSwapchainCommandBuffer: signals the frame's final timeline value on the graphics queue
    // once the frame's compute work and everything submitted to the graphics queue before it has
    // finished, so frame pacing stays ordered behind the GPU.
    void submitFrameEndWithoutSwapchain();

    // Gives the image an abandoned frame acquired and never drew to, if there is one, before acquiring another.
    vk::Result acquireNextImage(vk::SwapchainKHR swapchain,
                                uint32_t* imageIndex);

    vk::Result queuePresent(vk::SwapchainKHR swapchain,
                            uint32_t imageIndex) const;

    // Render-finished semaphores are indexed by swapchain image (not frame in flight), because
    // presentation may still be waiting on them after the frame's other work has completed.
    // Must be called whenever a swapchain is (re)created. Requires an idle device.
    void updateRenderFinishedSemaphores(uint32_t swapchainImageCount);

    // Lets go of the image an abandoned frame left, waiting on its semaphore so that it can be used again. Only before
    // the swapchain is replaced, which is what gives the image back; the device has to be idle before the next acquire.
    void releaseHeldImage();

    // Ends the current frame after an exception, whatever it submitted so far, in place of its remaining submissions.
    // An image it acquired goes to the next frame that acquires one. False, and nothing is done, if the frame had
    // already made its last submission, or none has begun since the last one that did.
    [[nodiscard]] bool abandonFrame();

    // Brings the timeline up to the current frame's final value after the frame was abandoned
    // (out-of-date swapchain at acquire), so later frame-pacing waits cannot deadlock.
    // Requires an idle device (no in-flight timeline signals).
    void completeAbortedFrame();

  protected:
    void destroyVulkanObjects() override;

  private:
    vk::raii::Semaphore m_timelineSemaphore = nullptr;

    std::vector<vk::raii::Semaphore> m_imageAvailableSemaphores; // indexed through m_imageAcquisition
    std::vector<vk::raii::Semaphore> m_renderFinishedSemaphores; // indexed by swapchain image

    ImageAcquisition m_imageAcquisition;

    // Times the wait for the frame slot.
    std::shared_ptr<Profiler> m_profiler;

    // Monotonic frame counter; the first beginFrame() makes it 1.
    uint64_t m_frameNumber = 0;

    // The last frame whose final timeline value is certain to be reached: every submission of it was made, or
    // abandonFrame ended it.
    uint64_t m_lastSubmittedFrame = 0;

    // Whether the current frame submitted compute, which decides whether later submissions wait for it.
    bool m_computeSubmitted = false;

    [[nodiscard]] uint64_t frameBaseValue() const;

    // For LogicalDevice::setFrameProgress. Waiting is safe while a frame is recorded: it covers only frames submitted
    // in full, and nothing they wait for comes from the frame being recorded.
    [[nodiscard]] FrameProgress getProgress(bool waitForSubmitted) const;

    void waitForTimelineValue(uint64_t value) const;

    void createSemaphores();
  };

} // namespace vke

#endif //VKE_FRAMESCHEDULER_H
