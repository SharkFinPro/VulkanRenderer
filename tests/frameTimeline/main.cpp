// Headless check of the frame timeline: a model of the timeline semaphore runs frames with and without compute and
// checks that no submission waits on a value that is never signaled, that signals only go up and that every frame
// reaches its end value. No engine, no GPU: ctest runs this.
#include "source/components/renderingManager/FrameTimeline.h"
#include <cstdint>
#include <iostream>
#include <optional>
#include <set>
#include <vector>

namespace {

  namespace ft = vke::FrameTimeline;

  int g_checks = 0;
  int g_failures = 0;

  void check(const bool condition,
             const char* name)
  {
    ++g_checks;

    if (!condition)
    {
      ++g_failures;
      std::cout << "FAIL: " << name << '\n';
    }
  }

  struct Submission {
    std::optional<uint64_t> wait;
    uint64_t signal;
  };

  // The submissions a frame makes, in order, the way FrameScheduler builds them.
  std::vector<Submission> frameSubmissions(const uint64_t frame,
                                           const bool compute)
  {
    std::vector<Submission> submissions;

    if (compute)
    {
      submissions.push_back({ std::nullopt, ft::baseValue(frame) + ft::computeFinished });
    }

    const auto computeWait = ft::computeWaitValue(frame, compute);

    submissions.push_back({ computeWait, ft::baseValue(frame) + ft::offscreenFinished });
    submissions.push_back({ computeWait, ft::baseValue(frame) + ft::swapchainFinished });

    return submissions;
  }

  // Runs frames in order; compute(frame) says whether a frame dispatches compute. Every submission can run only once
  // its wait value was signaled by an earlier submission (they execute in submission order here, which is the most
  // permissive schedule, so a wait that no earlier submission signals can never be satisfied).
  void runFrames(const uint64_t frames,
                 const uint64_t maxFramesInFlight,
                 bool (*compute)(uint64_t),
                 const char* name)
  {
    std::set<uint64_t> signaled { 0 };
    uint64_t counter = 0;
    bool waitsSatisfied = true;
    bool signalsIncrease = true;
    bool endsReached = true;
    bool slotWaitsSatisfied = true;

    for (uint64_t frame = 1; frame <= frames; ++frame)
    {
      if (const auto slotWait = ft::slotReuseWaitValue(frame, maxFramesInFlight))
      {
        slotWaitsSatisfied = slotWaitsSatisfied && signaled.contains(*slotWait);
      }

      for (const auto& submission : frameSubmissions(frame, compute(frame)))
      {
        if (submission.wait && !signaled.contains(*submission.wait))
        {
          waitsSatisfied = false;
        }

        signalsIncrease = signalsIncrease && submission.signal > counter;
        counter = submission.signal;
        signaled.insert(counter);
      }

      endsReached = endsReached && counter == ft::frameEndValue(frame) && counter / ft::signalsPerFrame == frame;
    }

    check(waitsSatisfied, name);
    check(signalsIncrease, name);
    check(endsReached, name);
    check(slotWaitsSatisfied, name);
  }

  void checkValues()
  {
    check(ft::baseValue(1) == 0 && ft::frameEndValue(1) == 3, "the first frame owns values 1 to 3");
    check(ft::baseValue(5) == 12 && ft::frameEndValue(5) == 15, "frame 5 owns values 13 to 15");
    check(!ft::slotReuseWaitValue(1, 2) && !ft::slotReuseWaitValue(2, 2), "the first frames wait for no slot");
    check(ft::slotReuseWaitValue(3, 2) == ft::frameEndValue(1), "frame 3 waits for the end of frame 1");
    check(!ft::computeWaitValue(4, false), "a frame without compute waits for no compute value");
    check(ft::computeWaitValue(4, true) == ft::baseValue(4) + ft::computeFinished, "a compute frame waits for its value");
  }

} // namespace

int main()
{
  checkValues();

  runFrames(50, 2, [](uint64_t) { return true; }, "compute every frame");
  runFrames(50, 2, [](uint64_t) { return false; }, "no compute at all");
  runFrames(50, 2, [](const uint64_t f) { return f % 2 == 0; }, "compute on alternate frames");
  runFrames(50, 2, [](const uint64_t f) { return f >= 10 && f < 20; }, "compute active then idle then active");
  runFrames(50, 3, [](const uint64_t f) { return f == 1 || f == 7 || f == 8; }, "sparse compute, three frames in flight");

  if (g_failures == 0)
  {
    std::cout << "frameTimeline: " << g_checks << " checks passed\n";
    return 0;
  }

  std::cout << "frameTimeline: " << g_failures << " of " << g_checks << " checks failed\n";
  return 1;
}
