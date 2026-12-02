#ifndef VKE_FRAMETIMELINE_H
#define VKE_FRAMETIMELINE_H

#include <cstdint>
#include <optional>

namespace vke {

  // The timeline semaphore values of a frame. Each frame owns the three values after (frameNumber - 1) * 3 and
  // reaches frameEndValue however it ends, so the counter divided by three is the number of completed frames.
  // The compute value is signaled only by a frame that submits compute; a frame without compute skips it, and
  // nothing waits on it then. Engine-independent: checked by the frameTimeline headless test.
  namespace FrameTimeline {

    inline constexpr uint64_t signalsPerFrame = 3;
    inline constexpr uint64_t computeFinished = 1;
    inline constexpr uint64_t offscreenFinished = 2;
    inline constexpr uint64_t swapchainFinished = 3;

    [[nodiscard]] constexpr uint64_t baseValue(const uint64_t frameNumber)
    {
      return (frameNumber - 1) * signalsPerFrame;
    }

    [[nodiscard]] constexpr uint64_t frameEndValue(const uint64_t frameNumber)
    {
      return baseValue(frameNumber) + swapchainFinished;
    }

    // The value the CPU waits for before reusing the frame-in-flight slot of frameNumber, if its previous frame
    // exists.
    [[nodiscard]] constexpr std::optional<uint64_t> slotReuseWaitValue(const uint64_t frameNumber,
                                                                       const uint64_t maxFramesInFlight)
    {
      if (frameNumber <= maxFramesInFlight)
      {
        return std::nullopt;
      }

      return frameEndValue(frameNumber - maxFramesInFlight);
    }

    // The compute value a later submission of the frame waits on: only when the frame submitted compute.
    [[nodiscard]] constexpr std::optional<uint64_t> computeWaitValue(const uint64_t frameNumber,
                                                                     const bool computeSubmitted)
    {
      if (!computeSubmitted)
      {
        return std::nullopt;
      }

      return baseValue(frameNumber) + computeFinished;
    }

    // How many entries of each submission's wait array are used. The compute wait is the last entry of every array
    // that has one, so a frame without compute drops it by shortening the count.

    // The offscreen submission's waits: [compute].
    [[nodiscard]] constexpr uint32_t offscreenWaitCount(const bool computeSubmitted)
    {
      return computeSubmitted ? 1u : 0u;
    }

    // The swapchain submission's waits: [offscreen finished, image available, compute].
    [[nodiscard]] constexpr uint32_t swapchainWaitCount(const bool computeSubmitted)
    {
      return computeSubmitted ? 3u : 2u;
    }

    // The no-swapchain frame end's waits: [compute].
    [[nodiscard]] constexpr uint32_t frameEndWaitCount(const bool computeSubmitted)
    {
      return computeSubmitted ? 1u : 0u;
    }

  } // namespace FrameTimeline

} // namespace vke

#endif //VKE_FRAMETIMELINE_H
