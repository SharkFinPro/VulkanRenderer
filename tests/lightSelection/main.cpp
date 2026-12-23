// Headless checks of which lights get shadow maps (LightSelection.h). No engine, no GPU: ctest runs this.
#include "source/components/lighting/lights/LightSelection.h"
#include <cstddef>
#include <cstdint>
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

  bool allCast(size_t)
  {
    return true;
  }

  // Each map's light names that map back, and no other light has one
  bool isConsistent(const vke::ShadowMapAssignment& assignment)
  {
    uint32_t mapped = 0;

    for (size_t light = 0; light < assignment.mapOf.size(); ++light)
    {
      const int32_t map = assignment.mapOf[light];

      if (map < 0)
      {
        continue;
      }

      ++mapped;

      if (static_cast<uint32_t>(map) >= assignment.count || assignment.lightOf[map] != light)
      {
        return false;
      }
    }

    return mapped == assignment.count;
  }

  void testNoLights()
  {
    check(isConsistent(vke::ShadowMapAssignment{}), "an assignment nobody filled maps no light");

    int calls = 0;
    const auto assignment = vke::assignShadowMaps(0, [&calls](size_t) {
      ++calls;
      return true;
    });

    check(assignment.count == 0 && isConsistent(assignment), "no lights get no maps");
    check(calls == 0, "no light is asked about when none is submitted");
  }

  void testUpToTheLimit()
  {
    const auto few = vke::assignShadowMaps(5, allCast);
    check(few.count == 5 && isConsistent(few), "fewer casters than maps all get one");
    check(few.mapOf[4] == 4 && few.mapOf[5] == -1, "maps follow submission order and stop at the last light");

    const auto full = vke::assignShadowMaps(16, allCast);
    check(full.count == 16 && full.mapOf[15] == 15 && isConsistent(full), "exactly as many casters as maps");
  }

  void testMoreCastersThanMaps()
  {
    const auto assignment = vke::assignShadowMaps(60, allCast);
    check(assignment.count == 16 && isConsistent(assignment), "sixty casters get sixteen maps");

    bool firstOnes = true;

    for (size_t i = 0; i < assignment.mapOf.size(); ++i)
    {
      firstOnes = firstOnes && assignment.mapOf[i] == (i < 16 ? static_cast<int32_t>(i) : -1);
    }

    check(firstOnes, "the first sixteen casters are the ones with maps");
  }

  void testNonCastersInterleaved()
  {
    const auto assignment = vke::assignShadowMaps(20, [](const size_t i) { return i % 2 == 1; });

    check(assignment.count == 10 && isConsistent(assignment), "only casters use maps");
    check(assignment.mapOf[0] == -1 && assignment.mapOf[1] == 0 && assignment.mapOf[2] == -1 && assignment.mapOf[3] == 1,
          "a light that casts nothing uses no map");
  }

  void testBeyondTheLightBuffer()
  {
    size_t highest = 0;
    bool askedAny = false;
    const auto assignment = vke::assignShadowMaps(100, [&](const size_t i) {
      highest = i > highest ? i : highest;
      askedAny = true;
      return i >= 64;
    });

    check(assignment.count == 0 && isConsistent(assignment), "casters after the buffered lights get nothing");
    check(askedAny && highest == 63, "a light outside the buffer is never asked about");

    const auto last = vke::assignShadowMaps(100, [](const size_t i) { return i >= 63; });
    check(last.count == 1 && last.lightOf[0] == 63, "the last buffered light can still get a map");
  }

  void testAskedOnlyAboutSubmitted()
  {
    bool inRange = true;
    const auto assignment = vke::assignShadowMaps(3, [&inRange](const size_t i) {
      inRange = inRange && i < 3;
      return false;
    });

    check(inRange && assignment.count == 0, "only submitted lights are asked about");
  }

} // namespace

int main()
{
  testNoLights();
  testUpToTheLimit();
  testMoreCastersThanMaps();
  testNonCastersInterleaved();
  testBeyondTheLightBuffer();
  testAskedOnlyAboutSubmitted();

  std::cout << g_checks - g_failures << " of " << g_checks << " checks passed\n";

  return g_failures == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
