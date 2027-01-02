// In which frames skinned rigs take a new pose. Needs no GPU.
#include "components/renderingManager/PoseUpdateRate.h"
#include "utilities/PoseTurns.h"
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <vector>

namespace {

  int g_failures = 0;

  void check(const bool condition,
             const char* name)
  {
    if (!condition)
    {
      ++g_failures;
      std::cout << "FAIL: " << name << '\n';
    }
  }

  void testSetting()
  {
    constexpr float infinity = std::numeric_limits<float>::infinity();
    constexpr float nan = std::numeric_limits<float>::quiet_NaN();
    const auto enabled = [](const float pixels, const uint32_t slowest) {
      return vke::PoseUpdateRate { .fullRatePixels = pixels, .slowestInterval = slowest }.isEnabled();
    };

    check(!vke::PoseUpdateRate {}.isEnabled(), "setting: off unless asked for");
    check(enabled(200.0f, 2), "setting: on");
    check(!enabled(-1.0f, 4) && !enabled(nan, 4) && !enabled(infinity, 4), "setting: off without a usable size");
    check(!enabled(200.0f, 0) && !enabled(200.0f, 1), "setting: off where no pose may be left out");
  }

  void testInterval()
  {
    // 200 pixels is the full rate, and a pixel covers 0.01
    const auto at = [](const float pixels) { return vke::poseInterval(pixels * pixels * 1e-4f, 1e-4f, 200.0f, 4); };

    check(at(1000.0f) == 1 && at(201.0f) == 1, "interval: a large rig takes each pose");
    check(at(150.0f) == 2 && at(101.0f) == 2, "interval: a smaller one every second");
    check(at(70.0f) == 3 && at(51.0f) == 4, "interval: then every third and fourth");
    check(at(10.0f) == 4 && at(0.001f) == 4, "interval: and never fewer than the slowest");

    constexpr float infinity = std::numeric_limits<float>::infinity();
    check(vke::poseInterval(1.0f, 0.0f, 200.0f, 4) == 1, "interval: with a camera inside, each");
    check(vke::poseInterval(0.0f, 0.0f, 200.0f, 4) == 1, "interval: of nothing seen from within, each");
    check(vke::poseInterval(infinity, infinity, 200.0f, 4) == 1, "interval: where it is not a number, each");
    check(vke::poseInterval(0.0f, 1.0f, 200.0f, 4) == 4, "interval: of a point, the slowest");
    check(vke::poseInterval(1.0f, infinity, 200.0f, 4) == 4, "interval: where no view looks, the slowest");
    check(vke::poseInterval(0.0f, 1.0f, 200.0f, 0) == 1, "interval: never 0");
  }

  void testEveryFrame()
  {
    vke::PoseTurns turns(3);
    bool all = true;

    check(!turns.take(1, 1), "every frame: nothing without a new pose");

    for (uint64_t frame = 2; frame < 20; ++frame)
    {
      turns.change();
      all = all && turns.take(frame, 1) && !turns.take(frame, 1);
    }

    check(all, "every frame: each pose, once");
  }

  // Rigs that all began in one frame and move in each
  void testSpread()
  {
    constexpr uint32_t interval = 4;
    std::vector<vke::PoseTurns> rigs;

    for (uint32_t i = 0; i < 100; ++i)
    {
      rigs.emplace_back(i);
      rigs.back().change();
      check(rigs.back().take(1, interval), "spread: a new rig takes its pose at once");
    }

    bool even = true;

    for (uint64_t frame = 2; frame < 40; ++frame)
    {
      const auto taken = std::ranges::count_if(rigs, [frame](vke::PoseTurns& rig) {
        rig.change();
        return rig.take(frame, interval);
      });
      even = even && taken == 25;
    }

    check(even, "spread: as many in every frame");
  }

  void testWaiting()
  {
    vke::PoseTurns turns(0);
    turns.change();
    check(turns.take(8, 4), "waiting: first drawn");

    turns.change();
    check(!turns.take(9, 4) && !turns.take(10, 4) && !turns.take(11, 4), "waiting: for its turn");
    check(turns.take(12, 4), "waiting: until it is there, with no newer pose");

    turns.change();
    check(!turns.take(13, 4) && turns.take(14, 1), "waiting: not once it is large");

    turns.change();
    check(!turns.take(15, 4), "waiting: again");
    turns.require();
    check(turns.take(15, 4), "waiting: not with what is to show at once");

    turns.change();
    check(turns.take(17, 1000), "waiting: not after a frame without it");
    turns.change();
    check(!turns.take(18, 1000), "waiting: drawn in the next");
    check(turns.take(20, 1000), "waiting: nor after the next such gap");

    // At rest for longer than the interval
    for (uint64_t frame = 21; frame < 30; ++frame)
    {
      check(!turns.take(frame, 4), "waiting: nothing to take at rest");
    }

    turns.change();
    check(turns.take(30, 4), "waiting: one that was at rest does not");
  }

  // However the interval changes, no pose is older than it
  void testChangingInterval()
  {
    constexpr std::array<uint32_t, 7> intervals { 4, 3, 7, 2, 5, 6, 3 };
    bool held = true;

    for (uint32_t phase = 0; phase < 12; ++phase)
    {
      vke::PoseTurns turns(phase);
      uint64_t last = 1;

      for (uint64_t frame = 1; frame < 200; ++frame)
      {
        const uint32_t interval = intervals[frame % intervals.size()];
        turns.change();

        if (turns.take(frame, interval))
        {
          last = frame;
        }

        held = held && frame - last < interval;
      }
    }

    check(held, "changing interval: no pose is older than it");
  }

} // namespace

int main()
{
  testSetting();
  testInterval();
  testEveryFrame();
  testSpread();
  testWaiting();
  testChangingInterval();

  if (g_failures == 0)
  {
    std::cout << "poseTurns: all checks passed\n";
    return EXIT_SUCCESS;
  }

  return EXIT_FAILURE;
}
