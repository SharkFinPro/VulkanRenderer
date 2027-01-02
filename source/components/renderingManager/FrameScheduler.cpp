#include "FrameScheduler.h"
#include "FrameTimeline.h"
#include "components/logicalDevice/LogicalDevice.h"
#include "components/profiler/Profiler.h"

namespace vke {

  FrameScheduler::FrameScheduler(std::shared_ptr<LogicalDevice> logicalDevice,
                                 std::shared_ptr<Profiler> profiler)
    : DeviceObject(std::move(logicalDevice)), m_imageAcquisition(m_logicalDevice->getMaxFramesInFlight()),
      m_profiler(std::move(profiler))
  {
    createSemaphores();

    m_logicalDevice->setFrameProgress([this](const bool waitForSubmitted) { return getProgress(waitForSubmitted); });
  }

  void FrameScheduler::destroyVulkanObjects()
  {
    m_logicalDevice->setFrameProgress(nullptr);

    m_renderFinishedSemaphores.clear();
    m_imageAvailableSemaphores.clear();
    m_timelineSemaphore.clear();
  }

  void FrameScheduler::beginFrame()
  {
    requireActive("FrameScheduler::beginFrame");

    m_frameNumber++;
    m_computeSubmitted = false;

    // Wait until the frame that last used this frame-in-flight slot has fully completed, so
    // its command buffers, uniform buffers and per-frame images can be reused.
    const auto maxFramesInFlight = m_logicalDevice->getMaxFramesInFlight();

    if (const auto waitValue = FrameTimeline::slotReuseWaitValue(m_frameNumber, maxFramesInFlight))
    {
      const CpuProfileScope wait(*m_profiler, "Wait for GPU", true);

      waitForTimelineValue(*waitValue);
    }

    // Frame k, however it ends (swapchain pass, no swapchain pass, or aborted), reaches the timeline
    // value k * signalsPerFrame, so the counter tells which frames are done without blocking.
    const uint64_t lastCompletedFrame = m_timelineSemaphore.getCounterValue() / FrameTimeline::signalsPerFrame;

    m_logicalDevice->beginFrameDestruction(m_frameNumber, lastCompletedFrame);
  }

  uint32_t FrameScheduler::getCurrentFrame() const
  {
    return static_cast<uint32_t>((m_frameNumber - 1) % m_logicalDevice->getMaxFramesInFlight());
  }

  void FrameScheduler::submitComputeCommandBuffer(const vk::CommandBuffer commandBuffer)
  {
    const vk::CommandBufferSubmitInfo commandBufferSubmitInfo {
      .commandBuffer = commandBuffer
    };

    const vk::SemaphoreSubmitInfo signalSemaphoreInfo {
      .semaphore = *m_timelineSemaphore,
      .value = frameBaseValue() + FrameTimeline::computeFinished,
      .stageMask = vk::PipelineStageFlagBits2::eAllCommands
    };

    const vk::SubmitInfo2 submitInfo {
      .commandBufferInfoCount = 1,
      .pCommandBufferInfos = &commandBufferSubmitInfo,
      .signalSemaphoreInfoCount = 1,
      .pSignalSemaphoreInfos = &signalSemaphoreInfo
    };

    m_logicalDevice->submitToComputeQueue(submitInfo);

    // Only now, since a submission that threw never signals the value the frame's later ones would wait for
    m_computeSubmitted = true;
  }

  void FrameScheduler::submitOffscreenCommandBuffer(const vk::CommandBuffer commandBuffer) const
  {
    // Compute writes the buffers the offscreen pass draws particles from: smoke vertex buffers, and the particle
    // systems' indirect draws and the storage buffers their vertex shader reads. The per-view particle sort is a compute
    // shader in this command buffer reading the step's particles and counters, so it waits at the compute stage too. A
    // frame without compute has nothing to wait for.
    const vk::SemaphoreSubmitInfo waitSemaphoreInfo {
      .semaphore = *m_timelineSemaphore,
      .value = FrameTimeline::computeWaitValue(m_frameNumber, m_computeSubmitted).value_or(0),
      .stageMask = vk::PipelineStageFlagBits2::eDrawIndirect | vk::PipelineStageFlagBits2::eVertexInput |
                   vk::PipelineStageFlagBits2::eVertexShader | vk::PipelineStageFlagBits2::eComputeShader
    };

    const vk::CommandBufferSubmitInfo commandBufferSubmitInfo {
      .commandBuffer = commandBuffer
    };

    const vk::SemaphoreSubmitInfo signalSemaphoreInfo {
      .semaphore = *m_timelineSemaphore,
      .value = frameBaseValue() + FrameTimeline::offscreenFinished,
      .stageMask = vk::PipelineStageFlagBits2::eAllCommands
    };

    const vk::SubmitInfo2 submitInfo {
      .waitSemaphoreInfoCount = FrameTimeline::offscreenWaitCount(m_computeSubmitted),
      .pWaitSemaphoreInfos = &waitSemaphoreInfo,
      .commandBufferInfoCount = 1,
      .pCommandBufferInfos = &commandBufferSubmitInfo,
      .signalSemaphoreInfoCount = 1,
      .pSignalSemaphoreInfos = &signalSemaphoreInfo
    };

    m_logicalDevice->submitToGraphicsQueue(submitInfo);
  }

  void FrameScheduler::submitSwapchainCommandBuffer(const uint32_t imageIndex,
                                                    const vk::CommandBuffer commandBuffer)
  {
    // The views' display images are sampled in the fragment shader (a view's ImGui window /
    // offscreenToSwapchain); the swapchain image is first written as a color attachment.
    //
    // Compute, when the frame submitted it, is awaited at every stage as well: the frame's final value must imply
    // the whole frame, compute included, has finished, because deferred destruction relies on it.
    const std::array waitSemaphoreInfos {
      vk::SemaphoreSubmitInfo {
        .semaphore = *m_timelineSemaphore,
        .value = frameBaseValue() + FrameTimeline::offscreenFinished,
        .stageMask = vk::PipelineStageFlagBits2::eFragmentShader
      },
      vk::SemaphoreSubmitInfo {
        .semaphore = *m_imageAvailableSemaphores[m_imageAcquisition.semaphoreOf(getCurrentFrame())],
        .stageMask = vk::PipelineStageFlagBits2::eColorAttachmentOutput
      },
      vk::SemaphoreSubmitInfo {
        .semaphore = *m_timelineSemaphore,
        .value = FrameTimeline::computeWaitValue(m_frameNumber, m_computeSubmitted).value_or(0),
        .stageMask = vk::PipelineStageFlagBits2::eAllCommands
      }
    };

    const vk::CommandBufferSubmitInfo commandBufferSubmitInfo {
      .commandBuffer = commandBuffer
    };

    const std::array signalSemaphoreInfos {
      vk::SemaphoreSubmitInfo {
        .semaphore = *m_timelineSemaphore,
        .value = frameBaseValue() + FrameTimeline::swapchainFinished,
        .stageMask = vk::PipelineStageFlagBits2::eAllCommands
      },
      vk::SemaphoreSubmitInfo {
        .semaphore = *m_renderFinishedSemaphores[imageIndex],
        .stageMask = vk::PipelineStageFlagBits2::eAllCommands
      }
    };

    const vk::SubmitInfo2 submitInfo {
      // The compute wait is last so a frame without compute drops it.
      .waitSemaphoreInfoCount = FrameTimeline::swapchainWaitCount(m_computeSubmitted),
      .pWaitSemaphoreInfos = waitSemaphoreInfos.data(),
      .commandBufferInfoCount = 1,
      .pCommandBufferInfos = &commandBufferSubmitInfo,
      .signalSemaphoreInfoCount = static_cast<uint32_t>(signalSemaphoreInfos.size()),
      .pSignalSemaphoreInfos = signalSemaphoreInfos.data()
    };

    m_logicalDevice->submitToGraphicsQueue(submitInfo);

    m_imageAcquisition.consumed();
    m_lastSubmittedFrame = m_frameNumber;
  }

  void FrameScheduler::submitFrameEndWithoutSwapchain()
  {
    // Graphics queue submission order covers the offscreen pass and detached windows; compute may run on another queue.
    const vk::SemaphoreSubmitInfo waitSemaphoreInfo {
      .semaphore = *m_timelineSemaphore,
      .value = FrameTimeline::computeWaitValue(m_frameNumber, m_computeSubmitted).value_or(0),
      .stageMask = vk::PipelineStageFlagBits2::eAllCommands
    };

    const vk::SemaphoreSubmitInfo signalSemaphoreInfo {
      .semaphore = *m_timelineSemaphore,
      .value = frameBaseValue() + FrameTimeline::swapchainFinished,
      .stageMask = vk::PipelineStageFlagBits2::eAllCommands
    };

    const vk::SubmitInfo2 submitInfo {
      .waitSemaphoreInfoCount = FrameTimeline::frameEndWaitCount(m_computeSubmitted),
      .pWaitSemaphoreInfos = &waitSemaphoreInfo,
      .signalSemaphoreInfoCount = 1,
      .pSignalSemaphoreInfos = &signalSemaphoreInfo
    };

    m_logicalDevice->submitToGraphicsQueue(submitInfo);

    m_lastSubmittedFrame = m_frameNumber;
  }

  vk::Result FrameScheduler::acquireNextImage(const vk::SwapchainKHR swapchain,
                                              uint32_t* imageIndex)
  {
    const uint32_t slot = getCurrentFrame();

    if (const auto heldImage = m_imageAcquisition.takeOver(slot))
    {
      *imageIndex = *heldImage;
      return vk::Result::eSuccess;
    }

    const vk::AcquireNextImageInfoKHR acquireInfo {
      .swapchain = swapchain,
      .timeout = UINT64_MAX,
      .semaphore = *m_imageAvailableSemaphores[m_imageAcquisition.semaphoreOf(slot)],
      .fence = nullptr,
      .deviceMask = 1
    };

    auto [result, index] = m_logicalDevice->acquireNextImage(acquireInfo);
    *imageIndex = index;

    if (result == vk::Result::eSuccess || result == vk::Result::eSuboptimalKHR)
    {
      m_imageAcquisition.acquired(slot, index);
    }

    return result;
  }

  vk::Result FrameScheduler::queuePresent(const vk::SwapchainKHR swapchain,
                                          const uint32_t imageIndex) const
  {
    const vk::PresentInfoKHR presentInfo {
      .waitSemaphoreCount = 1,
      .pWaitSemaphores = &*m_renderFinishedSemaphores[imageIndex],
      .swapchainCount = 1,
      .pSwapchains = &swapchain,
      .pImageIndices = &imageIndex,
      .pResults = nullptr
    };

    return m_logicalDevice->queuePresent(presentInfo);
  }

  void FrameScheduler::updateRenderFinishedSemaphores(const uint32_t swapchainImageCount)
  {
    m_renderFinishedSemaphores.clear();
    m_renderFinishedSemaphores.reserve(swapchainImageCount);

    constexpr vk::SemaphoreCreateInfo semaphoreInfo {};

    for (uint32_t i = 0; i < swapchainImageCount; i++)
    {
      m_renderFinishedSemaphores.emplace_back(m_logicalDevice->createSemaphore(semaphoreInfo));
    }
  }

  void FrameScheduler::releaseHeldImage()
  {
    const auto semaphore = m_imageAcquisition.heldSemaphore();

    if (!semaphore)
    {
      return;
    }

    const vk::SemaphoreSubmitInfo waitSemaphoreInfo {
      .semaphore = *m_imageAvailableSemaphores[*semaphore],
      .stageMask = vk::PipelineStageFlagBits2::eAllCommands
    };

    const vk::SubmitInfo2 submitInfo {
      .waitSemaphoreInfoCount = 1,
      .pWaitSemaphoreInfos = &waitSemaphoreInfo
    };

    m_logicalDevice->submitToGraphicsQueue(submitInfo);

    m_imageAcquisition.consumed();
  }

  bool FrameScheduler::abandonFrame()
  {
    if (m_lastSubmittedFrame == m_frameNumber)
    {
      return false;
    }

    submitFrameEndWithoutSwapchain();

    return true;
  }

  void FrameScheduler::completeAbortedFrame()
  {
    const uint64_t frameEndValue = FrameTimeline::frameEndValue(m_frameNumber);

    if (m_timelineSemaphore.getCounterValue() < frameEndValue)
    {
      const vk::SemaphoreSignalInfo signalInfo {
        .semaphore = *m_timelineSemaphore,
        .value = frameEndValue
      };

      m_logicalDevice->signalSemaphore(signalInfo);
    }

    // Only now, since getProgress waits for the value of the last submitted frame
    m_lastSubmittedFrame = m_frameNumber;
  }

  uint64_t FrameScheduler::frameBaseValue() const
  {
    return FrameTimeline::baseValue(m_frameNumber);
  }

  FrameProgress FrameScheduler::getProgress(const bool waitForSubmitted) const
  {
    if (waitForSubmitted && m_lastSubmittedFrame > 0)
    {
      const CpuProfileScope wait(*m_profiler, "Wait to free memory", true);

      waitForTimelineValue(FrameTimeline::frameEndValue(m_lastSubmittedFrame));
    }

    return {
      .completedFrame = m_timelineSemaphore.getCounterValue() / FrameTimeline::signalsPerFrame,
      .recording = m_frameNumber != m_lastSubmittedFrame
    };
  }

  void FrameScheduler::waitForTimelineValue(const uint64_t value) const
  {
    const vk::SemaphoreWaitInfo waitInfo {
      .semaphoreCount = 1,
      .pSemaphores = &*m_timelineSemaphore,
      .pValues = &value
    };

    m_logicalDevice->waitSemaphores(waitInfo);
  }

  void FrameScheduler::createSemaphores()
  {
    constexpr vk::SemaphoreTypeCreateInfo timelineTypeCreateInfo {
      .semaphoreType = vk::SemaphoreType::eTimeline,
      .initialValue = 0
    };

    const vk::SemaphoreCreateInfo timelineCreateInfo {
      .pNext = &timelineTypeCreateInfo
    };

    m_timelineSemaphore = m_logicalDevice->createSemaphore(timelineCreateInfo);

    const auto maxFramesInFlight = m_logicalDevice->getMaxFramesInFlight();

    m_imageAvailableSemaphores.reserve(maxFramesInFlight);

    for (uint32_t i = 0; i < maxFramesInFlight; i++)
    {
      constexpr vk::SemaphoreCreateInfo semaphoreInfo {};

      m_imageAvailableSemaphores.emplace_back(m_logicalDevice->createSemaphore(semaphoreInfo));
    }
  }

} // namespace vke
