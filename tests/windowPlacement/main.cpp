// Headless checks of the placement math behind Window::setFullscreen. No engine, no GPU: ctest runs this.
#include "source/components/window/WindowPlacement.h"
#include <array>
#include <climits>
#include <cstdlib>
#include <iostream>

namespace {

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

  bool equal(const vke::WindowRect& a,
             const vke::WindowRect& b)
  {
    return a.x == b.x && a.y == b.y && a.width == b.width && a.height == b.height;
  }

  // Two 1920x1080 monitors side by side, the second to the left of the primary (negative coordinates, as Windows
  // reports a monitor left of the primary), and a 2560x1440 one above the primary.
  constexpr std::array<vke::WindowRect, 3> MONITORS {{
    { 0, 0, 1920, 1080 },
    { -1920, 0, 1920, 1080 },
    { 0, -1440, 2560, 1440 }
  }};

  // The same monitors less a 40 pixel taskbar along their bottom edges.
  constexpr std::array<vke::WindowRect, 3> WORK_AREAS {{
    { 0, 0, 1920, 1040 },
    { -1920, 0, 1920, 1040 },
    { 0, -1440, 2560, 1400 }
  }};

  void checkMonitorChoice()
  {
    check(vke::findMostOverlappedArea({ 100, 100, 800, 600 }, MONITORS) == 0, "a window inside the primary picks it");
    check(vke::findMostOverlappedArea({ -1000, 200, 800, 600 }, MONITORS) == 1, "negative coordinates pick the left monitor");
    check(vke::findMostOverlappedArea({ 100, -1000, 800, 600 }, MONITORS) == 2, "a window above picks the upper monitor");

    // 300 pixels of width on the left monitor, 500 on the primary.
    check(vke::findMostOverlappedArea({ -300, 100, 800, 600 }, MONITORS) == 0, "a straddling window picks the larger share");
    check(vke::findMostOverlappedArea({ -500, 100, 800, 600 }, MONITORS) == 1, "the larger share wins on either side");

    // Exactly half on each: the first listed wins, so the choice doesn't flip between calls.
    check(vke::findMostOverlappedArea({ -400, 100, 800, 600 }, MONITORS) == 0, "equal shares pick the first listed");

    // Touching edges share no pixels.
    check(vke::findMostOverlappedArea({ 1920, 0, 800, 600 }, MONITORS) == std::nullopt, "an edge-adjacent window overlaps nothing");
    check(vke::findMostOverlappedArea({ 5000, 5000, 800, 600 }, MONITORS) == std::nullopt, "an off-screen window overlaps nothing");
    check(vke::findMostOverlappedArea({ 100, 100, 800, 600 }, {}) == std::nullopt, "no monitors overlaps nothing");
    check(vke::findMostOverlappedArea({ 100, 100, 0, 0 }, MONITORS) == std::nullopt, "an empty window overlaps nothing");

    // Extents near the int range must not overflow into a negative or wrapped overlap.
    constexpr std::array<vke::WindowRect, 1> huge {{ { INT_MIN / 2, INT_MIN / 2, INT_MAX, INT_MAX } }};
    check(vke::findMostOverlappedArea({ 0, 0, INT_MAX / 2, INT_MAX / 2 }, huge) == 0, "large extents don't overflow");

    // Right edges past INT_MAX: 32-bit sums would wrap negative and report no overlap.
    constexpr std::array<vke::WindowRect, 1> farRight {{ { INT_MAX - 20, 0, 100, 100 } }};
    check(vke::findMostOverlappedArea({ INT_MAX - 10, 0, 100, 100 }, farRight) == 0, "edges past INT_MAX still overlap");

    // A 70000 x 70000 overlap is larger than a 40000 x 40000 one, but in 32 bits it wraps below it.
    constexpr std::array<vke::WindowRect, 2> large {{ { 0, 0, 40000, 40000 }, { 0, 0, 70000, 70000 } }};
    check(vke::findMostOverlappedArea({ 0, 0, 70000, 70000 }, large) == 1, "areas beyond 32 bits compare correctly");
  }

  void checkCentering()
  {
    check(equal(vke::centerInArea(800, 600, WORK_AREAS[0]), { 560, 220, 800, 600 }), "centers in the primary work area");
    check(equal(vke::centerInArea(800, 600, WORK_AREAS[1]), { -1360, 220, 800, 600 }), "centers in an offset work area");

    // Too wide and too tall: keeps its size, pinned to the top-left so its title bar stays reachable.
    check(equal(vke::centerInArea(2000, 1200, WORK_AREAS[0]), { 0, 0, 2000, 1200 }), "an oversized window keeps its size at the corner");
    check(equal(vke::centerInArea(2000, 600, WORK_AREAS[2]), { 280, -1040, 2000, 600 }), "each axis centers on its own");
  }

  void checkRestore()
  {
    // The round trip: a placement still on a monitor comes back exactly, wherever it is.
    constexpr vke::WindowRect onPrimary { 137, 91, 800, 600 };
    check(equal(vke::restoreWindowedRect(onPrimary, WORK_AREAS, WORK_AREAS[0]), onPrimary), "restores a placement on the primary");

    constexpr vke::WindowRect onLeft { -1700, 300, 1024, 768 };
    check(equal(vke::restoreWindowedRect(onLeft, WORK_AREAS, WORK_AREAS[0]), onLeft), "restores a placement on another monitor");

    // Partly off screen is how the user left it, so it is kept too.
    constexpr vke::WindowRect straddling { 1700, 900, 800, 600 };
    check(equal(vke::restoreWindowedRect(straddling, WORK_AREAS, WORK_AREAS[0]), straddling), "keeps a partly visible placement");

    // The left monitor was unplugged while fullscreen: the saved size comes back, centered on the fallback.
    constexpr std::array<vke::WindowRect, 1> primaryOnly {{ WORK_AREAS[0] }};
    check(equal(vke::restoreWindowedRect(onLeft, primaryOnly, WORK_AREAS[0]), { 448, 136, 1024, 768 }), "recenters when its monitor is gone");

    check(equal(vke::restoreWindowedRect(onPrimary, {}, WORK_AREAS[2]), { 880, -1040, 800, 600 }), "recenters when no monitor is listed");
  }

  void checkScaledCentering()
  {
    // A 1280x720 config on a 125% monitor opens at 1600x900, as GLFW_SCALE_TO_MONITOR sizes a windowed creation.
    check(equal(vke::centerScaledInArea(1280, 720, 1.25f, 1.25f, WORK_AREAS[0]), { 160, 70, 1600, 900 }), "scales by 1.25");
    check(equal(vke::centerScaledInArea(800, 450, 2.0f, 2.0f, WORK_AREAS[0]), { 160, 70, 1600, 900 }), "scales by 2");
    check(equal(vke::centerScaledInArea(800, 450, 2.0f, 1.0f, WORK_AREAS[0]), { 160, 295, 1600, 450 }), "scales each axis on its own");

    // A scale of 1 is the plain centered size.
    check(equal(vke::centerScaledInArea(800, 600, 1.0f, 1.0f, WORK_AREAS[0]), vke::centerInArea(800, 600, WORK_AREAS[0])), "a scale of 1 is a no-op");
    check(equal(vke::centerScaledInArea(800, 600, 0.0f, -1.0f, WORK_AREAS[0]), vke::centerInArea(800, 600, WORK_AREAS[0])), "a non-positive scale counts as 1");

    // A size remembered from a windowed window (already scaled) goes back through restoreWindowedRect untouched.
    constexpr vke::WindowRect remembered { 160, 70, 1600, 900 };
    check(equal(vke::restoreWindowedRect(remembered, WORK_AREAS, WORK_AREAS[0]), remembered), "a remembered windowed size is not rescaled");

    // Clamped to the work area, then centered, so the window stays fully visible.
    check(equal(vke::centerScaledInArea(1280, 720, 2.0f, 2.0f, WORK_AREAS[0]), { 0, 0, 1920, 1040 }), "clamps to the work area");
    check(equal(vke::centerScaledInArea(1280, 720, 2.0f, 1.0f, WORK_AREAS[1]), { -1920, 160, 1920, 720 }), "clamps one axis only");
  }

} // namespace

int main()
{
  checkMonitorChoice();
  checkCentering();
  checkRestore();
  checkScaledCentering();

  std::cout << g_checks - g_failures << " of " << g_checks << " checks passed\n";

  return g_failures == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
