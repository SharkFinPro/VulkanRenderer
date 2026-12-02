// Headless check of the frame timeline: a model of the timeline semaphore runs frames with and without compute and
// checks that no submission waits on a value that is never signaled, that signals only go up and that every frame
// reaches its end value. Each submission's waits are built from the wait count helpers FrameScheduler uses. No
// engine, no GPU: ctest runs this.
#include "source/components/renderingManager/FrameTimeline.h"
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <iostream>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace {

  namespace ft = vke::FrameTimeline;

  int g_checks = 0;
  int g_failures = 0;

  void check(const bool condition,
             const std::string& name)
  {
    ++g_checks;

    if (!condition)
    {
      ++g_failures;
      std::cout << "FAIL: " << name << '\n';
    }
  }

  enum class WaitKind { offscreenFinished, imageAvailable, compute };

  struct Wait {
    WaitKind kind;
    std::optional<uint64_t> value; // empty for a binary semaphore
  };

  struct Submission {
    std::vector<Wait> waits;
    uint64_t signal;
    bool isCompute = false;
  };

  // The entries of a full wait array that a submit info's wait count selects.
  std::vector<Wait> usedWaits(const std::vector<Wait>& full,
                              const uint32_t count)
  {
    return { full.begin(), full.begin() + static_cast<std::ptrdiff_t>(std::min<std::size_t>(count, full.size())) };
  }

  // The submissions a frame makes, in order, with the full wait array and the count FrameScheduler uses for each.
  // With withoutSwapchain the last one is the no-swapchain frame end in place of the swapchain submission.
  std::vector<Submission> frameSubmissions(const uint64_t frame,
                                           const bool compute,
                                           const bool withoutSwapchain)
  {
    std::vector<Submission> submissions;

    if (compute)
    {
      submissions.push_back({ {}, ft::baseValue(frame) + ft::computeFinished, true });
    }

    // A frame without compute has no compute value; FrameScheduler passes 0 in that slot and relies on the count.
    const Wait computeWait { WaitKind::compute, ft::computeWaitValue(frame, compute) };

    submissions.push_back({ usedWaits({ computeWait }, ft::offscreenWaitCount(compute)),
                            ft::baseValue(frame) + ft::offscreenFinished });

    if (withoutSwapchain)
    {
      submissions.push_back({ usedWaits({ computeWait }, ft::frameEndWaitCount(compute)),
                              ft::baseValue(frame) + ft::swapchainFinished });
    }
    else
    {
      const std::vector<Wait> swapchainWaits {
        { WaitKind::offscreenFinished, ft::baseValue(frame) + ft::offscreenFinished },
        { WaitKind::imageAvailable, std::nullopt },
        computeWait
      };

      submissions.push_back({ usedWaits(swapchainWaits, ft::swapchainWaitCount(compute)),
                              ft::baseValue(frame) + ft::swapchainFinished });
    }

    return submissions;
  }

  // Runs frames in order; compute(frame) says whether a frame dispatches compute. Every submission can run only once
  // its wait values were signaled by an earlier submission (they execute in submission order here, which is the most
  // permissive schedule, so a wait that no earlier submission signals can never be satisfied).
  void runFrames(const uint64_t frames,
                 const uint64_t maxFramesInFlight,
                 bool (*compute)(uint64_t),
                 const bool withoutSwapchain,
                 const std::string& pattern)
  {
    std::set<uint64_t> signaled { 0 };
    uint64_t counter = 0;
    bool waitsSatisfied = true;
    bool noComputeWaitWithoutCompute = true;
    bool computeWaitPresentWithCompute = true;
    bool computeWaitLast = true;
    bool signalsIncrease = true;
    bool endsReached = true;
    bool slotWaitsSatisfied = true;

    for (uint64_t frame = 1; frame <= frames; ++frame)
    {
      const bool hasCompute = compute(frame);

      if (const auto slotWait = ft::slotReuseWaitValue(frame, maxFramesInFlight))
      {
        slotWaitsSatisfied = slotWaitsSatisfied && signaled.contains(*slotWait);
      }

      for (const auto& submission : frameSubmissions(frame, hasCompute, withoutSwapchain))
      {
        bool hasComputeWait = false;

        for (std::size_t i = 0; i < submission.waits.size(); ++i)
        {
          const auto& wait = submission.waits[i];

          if (wait.value && !signaled.contains(*wait.value))
          {
            waitsSatisfied = false;
          }

          if (wait.kind == WaitKind::compute)
          {
            hasComputeWait = true;
            computeWaitLast = computeWaitLast && i + 1 == submission.waits.size();
          }
        }

        if (!submission.isCompute)
        {
          noComputeWaitWithoutCompute = noComputeWaitWithoutCompute && (hasCompute || !hasComputeWait);
          computeWaitPresentWithCompute = computeWaitPresentWithCompute && (!hasCompute || hasComputeWait);
        }

        signalsIncrease = signalsIncrease && submission.signal > counter;
        counter = submission.signal;
        signaled.insert(counter);
      }

      endsReached = endsReached && counter == ft::frameEndValue(frame) && counter / ft::signalsPerFrame == frame;
    }

    const std::string suffix = " [" + pattern + (withoutSwapchain ? ", no swapchain]" : "]");

    check(waitsSatisfied, "every wait is on a signaled value" + suffix);
    check(noComputeWaitWithoutCompute, "no compute wait on a frame without compute" + suffix);
    check(computeWaitPresentWithCompute, "every later submission waits for compute on a compute frame" + suffix);
    check(computeWaitLast, "the compute wait is the last wait of its submission" + suffix);
    check(signalsIncrease, "signals only go up" + suffix);
    check(endsReached, "every frame reaches its end value" + suffix);
    check(slotWaitsSatisfied, "every slot reuse wait is on a signaled value" + suffix);
  }

  void runPatterns(const bool withoutSwapchain)
  {
    runFrames(50, 2, [](uint64_t) { return true; }, withoutSwapchain, "compute every frame");
    runFrames(50, 2, [](uint64_t) { return false; }, withoutSwapchain, "no compute at all");
    runFrames(50, 2, [](const uint64_t f) { return f % 2 == 0; }, withoutSwapchain, "compute on alternate frames");
    runFrames(50, 2, [](const uint64_t f) { return f >= 10 && f < 20; }, withoutSwapchain,
              "compute active then idle then active");
    runFrames(50, 3, [](const uint64_t f) { return f == 1 || f == 7 || f == 8; }, withoutSwapchain,
              "sparse compute, three frames in flight");
  }

  void checkValues()
  {
    check(ft::baseValue(1) == 0 && ft::frameEndValue(1) == 3, "the first frame owns values 1 to 3");
    check(ft::baseValue(5) == 12 && ft::frameEndValue(5) == 15, "frame 5 owns values 13 to 15");
    check(!ft::slotReuseWaitValue(1, 2) && !ft::slotReuseWaitValue(2, 2), "the first frames wait for no slot");
    check(ft::slotReuseWaitValue(3, 2) == ft::frameEndValue(1), "frame 3 waits for the end of frame 1");
    check(!ft::computeWaitValue(4, false), "a frame without compute waits for no compute value");
    check(ft::computeWaitValue(4, true) == ft::baseValue(4) + ft::computeFinished, "a compute frame waits for its value");
    check(ft::offscreenWaitCount(false) == 0 && ft::offscreenWaitCount(true) == 1, "offscreen wait count is 0 or 1");
    check(ft::swapchainWaitCount(false) == 2 && ft::swapchainWaitCount(true) == 3, "swapchain wait count is 2 or 3");
    check(ft::frameEndWaitCount(false) == 0 && ft::frameEndWaitCount(true) == 1, "frame end wait count is 0 or 1");
  }

} // namespace

int main()
{
  checkValues();

  runPatterns(false);
  runPatterns(true);

  if (g_failures == 0)
  {
    std::cout << "frameTimeline: " << g_checks << " checks passed\n";
    return 0;
  }

  std::cout << "frameTimeline: " << g_failures << " of " << g_checks << " checks failed\n";
  return 1;
}
