// Headless check of the frame timeline: a model of the timeline semaphore runs frames with and without compute and
// checks that no submission waits on a value that is never signaled, that signals only go up and that every frame
// reaches its end value. Each submission's waits are built from the wait count helpers FrameScheduler uses. A second
// model runs every short sequence of frames, abandoned ones among them, and checks that an acquired swapchain image is
// drawn to or kept for a later frame and that its semaphore is signaled and waited on in turn. No engine, no GPU:
// ctest runs this.
#include "source/components/renderingManager/FrameTimeline.h"
#include "source/components/renderingManager/ImageAcquisition.h"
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

  // abandoned: an exception ended the frame before its offscreen submission. Later ones make the submissions of
  // withoutSwapchain.
  enum class FrameEnd { swapchain, withoutSwapchain, abandoned };

  const char* nameOf(const FrameEnd end)
  {
    switch (end)
    {
      case FrameEnd::withoutSwapchain: return ", no swapchain";
      case FrameEnd::abandoned: return ", abandoned";
      default: return "";
    }
  }

  // The entries of a full wait array that a submit info's wait count selects.
  std::vector<Wait> usedWaits(const std::vector<Wait>& full,
                              const uint32_t count)
  {
    return { full.begin(), full.begin() + static_cast<std::ptrdiff_t>(std::min<std::size_t>(count, full.size())) };
  }

  // The submissions a frame makes, in order, with the full wait array and the count FrameScheduler uses for each.
  // Unless the end is swapchain, the last one is the no-swapchain frame end in place of the swapchain submission.
  std::vector<Submission> frameSubmissions(const uint64_t frame,
                                           const bool compute,
                                           const FrameEnd end)
  {
    std::vector<Submission> submissions;

    if (compute)
    {
      submissions.push_back({ {}, ft::baseValue(frame) + ft::computeFinished, true });
    }

    // A frame without compute has no compute value; FrameScheduler passes 0 in that slot and relies on the count.
    const Wait computeWait { WaitKind::compute, ft::computeWaitValue(frame, compute) };

    if (end != FrameEnd::abandoned)
    {
      submissions.push_back({ usedWaits({ computeWait }, ft::offscreenWaitCount(compute)),
                              ft::baseValue(frame) + ft::offscreenFinished });
    }

    if (end != FrameEnd::swapchain)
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

  // What runFrames observed; each field stays true while its invariant holds
  struct Findings {
    bool waitsSatisfied = true;
    bool noComputeWaitWithoutCompute = true;
    bool computeWaitPresentWithCompute = true;
    bool computeWaitLast = true;
    bool signalsIncrease = true;
    bool endsReached = true;
    bool slotWaitsSatisfied = true;
  };

  // Checks one submission's waits against the values signaled so far
  void inspectWaits(const Submission& submission,
                    const bool hasCompute,
                    const std::set<uint64_t>& signaled,
                    Findings& findings)
  {
    bool hasComputeWait = false;

    for (std::size_t i = 0; i < submission.waits.size(); ++i)
    {
      const auto& wait = submission.waits[i];

      findings.waitsSatisfied = findings.waitsSatisfied && (!wait.value || signaled.contains(*wait.value));

      if (wait.kind == WaitKind::compute)
      {
        hasComputeWait = true;
        findings.computeWaitLast = findings.computeWaitLast && i + 1 == submission.waits.size();
      }
    }

    if (!submission.isCompute)
    {
      findings.noComputeWaitWithoutCompute = findings.noComputeWaitWithoutCompute && (hasCompute || !hasComputeWait);
      findings.computeWaitPresentWithCompute = findings.computeWaitPresentWithCompute && (!hasCompute || hasComputeWait);
    }
  }

  void reportFindings(const Findings& findings,
                      const FrameEnd end,
                      const std::string& pattern)
  {
    const std::string suffix = " [" + pattern + nameOf(end) + "]";

    check(findings.waitsSatisfied, "every wait is on a signaled value" + suffix);
    check(findings.noComputeWaitWithoutCompute, "no compute wait on a frame without compute" + suffix);
    check(findings.computeWaitPresentWithCompute, "every later submission waits for compute on a compute frame" + suffix);
    check(findings.computeWaitLast, "the compute wait is the last wait of its submission" + suffix);
    check(findings.signalsIncrease, "signals only go up" + suffix);
    check(findings.endsReached, "every frame reaches its end value" + suffix);
    check(findings.slotWaitsSatisfied, "every slot reuse wait is on a signaled value" + suffix);
  }

  // Runs frames in order; compute(frame) says whether a frame dispatches compute. Every submission can run only once
  // its wait values were signaled by an earlier submission (they execute in submission order here, which is the most
  // permissive schedule, so a wait that no earlier submission signals can never be satisfied).
  void runFrames(const uint64_t frames,
                 const uint64_t maxFramesInFlight,
                 bool (*compute)(uint64_t),
                 const FrameEnd end,
                 const std::string& pattern)
  {
    std::set<uint64_t> signaled { 0 };
    uint64_t counter = 0;
    Findings findings;

    for (uint64_t frame = 1; frame <= frames; ++frame)
    {
      const bool hasCompute = compute(frame);

      if (const auto slotWait = ft::slotReuseWaitValue(frame, maxFramesInFlight))
      {
        findings.slotWaitsSatisfied = findings.slotWaitsSatisfied && signaled.contains(*slotWait);
      }

      for (const auto& submission : frameSubmissions(frame, hasCompute, end))
      {
        inspectWaits(submission, hasCompute, signaled, findings);

        findings.signalsIncrease = findings.signalsIncrease && submission.signal > counter;
        counter = submission.signal;
        signaled.insert(counter);
      }

      findings.endsReached = findings.endsReached && counter == ft::frameEndValue(frame) &&
                             counter / ft::signalsPerFrame == frame;
    }

    reportFindings(findings, end, pattern);
  }

  void runPatterns(const FrameEnd end)
  {
    runFrames(50, 2, [](uint64_t) { return true; }, end, "compute every frame");
    runFrames(50, 2, [](uint64_t) { return false; }, end, "no compute at all");
    runFrames(50, 2, [](const uint64_t f) { return f % 2 == 0; }, end, "compute on alternate frames");
    runFrames(50, 2, [](const uint64_t f) { return f >= 10 && f < 20; }, end,
              "compute active then idle then active");
    runFrames(50, 3, [](const uint64_t f) { return f == 1 || f == 7 || f == 8; }, end,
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

  // What a frame does with the swapchain image
  enum class ImageUse {
    presented,
    abandonedBeforeAcquire, // a frame without a swapchain pass does the same
    abandonedAfterAcquire,
    rebuilt // the swapchain is rebuilt first, then the frame presents
  };

  constexpr uint32_t s_imageUses = 4;

  // Plays frames against binary semaphores and a swapchain the way FrameScheduler does
  class AcquisitionModel {
  public:
    explicit AcquisitionModel(const uint32_t framesInFlight)
      : m_framesInFlight(framesInFlight), m_acquisition(framesInFlight), m_semaphores(framesInFlight)
    {}

    void runFrame(const ImageUse use)
    {
      const uint32_t slot = m_frame++ % m_framesInFlight;

      if (use == ImageUse::abandonedBeforeAcquire)
      {
        return;
      }

      if (use == ImageUse::rebuilt)
      {
        rebuild();
      }

      const uint32_t image = acquire(slot);

      if (use != ImageUse::abandonedAfterAcquire)
      {
        present(slot, image);
      }
    }

    // Every rule held so far
    [[nodiscard]] bool isValid() const
    {
      return m_valid;
    }

  private:
    struct Semaphore {
      bool signaled = false;
      std::optional<uint32_t> waitedBy; // the frame whose submission last waited on it, until the device is idle
    };

    uint32_t m_framesInFlight;
    vke::ImageAcquisition m_acquisition;
    std::vector<Semaphore> m_semaphores;
    std::optional<uint32_t> m_unpresented;
    uint32_t m_nextImage = 0;
    uint32_t m_frame = 0; // one past the frame that runs
    bool m_valid = true;

    void require(const bool condition)
    {
      m_valid = m_valid && condition;
    }

    uint32_t acquire(const uint32_t slot)
    {
      if (const auto held = m_acquisition.takeOver(slot))
      {
        require(held == m_unpresented);
        return *held;
      }

      // The frame that waited on it has to be finished, which the running frame knows only of those framesInFlight back
      Semaphore& semaphore = m_semaphores[m_acquisition.semaphoreOf(slot)];
      require(!semaphore.signaled && (!semaphore.waitedBy || *semaphore.waitedBy + m_framesInFlight <= m_frame));
      require(!m_unpresented);

      semaphore.signaled = true;
      m_unpresented = m_nextImage++;
      m_acquisition.acquired(slot, *m_unpresented);

      return *m_unpresented;
    }

    void present(const uint32_t slot,
                 const uint32_t image)
    {
      wait(m_acquisition.semaphoreOf(slot));
      require(m_unpresented == image);
      m_unpresented.reset();
    }

    void rebuild()
    {
      const auto held = m_acquisition.heldSemaphore();
      require(held.has_value() == m_unpresented.has_value());

      if (held)
      {
        wait(*held);
      }

      m_unpresented.reset();

      for (Semaphore& semaphore : m_semaphores)
      {
        semaphore.waitedBy.reset();
      }
    }

    void wait(const uint32_t index)
    {
      Semaphore& semaphore = m_semaphores[index];
      require(semaphore.signaled);

      semaphore.signaled = false;
      semaphore.waitedBy = m_frame;
      m_acquisition.consumed();
    }
  };

  // Every sequence of the given length, each read off the digits of a number
  bool runSequences(const uint32_t framesInFlight,
                    const uint32_t length)
  {
    uint32_t sequences = 1;

    for (uint32_t i = 0; i < length; ++i)
    {
      sequences *= s_imageUses;
    }

    for (uint32_t sequence = 0; sequence < sequences; ++sequence)
    {
      AcquisitionModel model(framesInFlight);

      for (uint32_t i = 0, rest = sequence; i < length; ++i, rest /= s_imageUses)
      {
        model.runFrame(static_cast<ImageUse>(rest % s_imageUses));
      }

      if (!model.isValid())
      {
        return false;
      }
    }

    return true;
  }

  void checkAcquisitions()
  {
    vke::ImageAcquisition acquisition(2);

    check(!acquisition.takeOver(0) && !acquisition.heldSemaphore(), "no image is held at first");

    acquisition.acquired(0, 7);
    check(acquisition.takeOver(1) == 7u, "the next frame takes over the image of an abandoned one");
    check(acquisition.semaphoreOf(1) == 0 && acquisition.semaphoreOf(0) == 1, "the slots exchange their semaphores");
    check(acquisition.heldSemaphore() == 0u, "the image keeps the semaphore it was acquired with");

    acquisition.consumed();
    check(!acquisition.takeOver(0) && !acquisition.heldSemaphore(), "an image drawn to is not held");

    for (const uint32_t framesInFlight : { 1u, 2u, 3u })
    {
      check(runSequences(framesInFlight, 7),
            "every image is presented once and every semaphore waited on, " + std::to_string(framesInFlight) +
            " in flight");
    }
  }

} // namespace

int main()
{
  checkValues();

  runPatterns(FrameEnd::swapchain);
  runPatterns(FrameEnd::withoutSwapchain);
  runPatterns(FrameEnd::abandoned);

  checkAcquisitions();

  if (g_failures == 0)
  {
    std::cout << "frameTimeline: " << g_checks << " checks passed\n";
    return 0;
  }

  std::cout << "frameTimeline: " << g_failures << " of " << g_checks << " checks failed\n";
  return 1;
}
