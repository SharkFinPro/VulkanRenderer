// Headless checks of the light cull math (LightCull.h), which mirrors the lit fragment shaders' subgroup light cull.
// No engine, no GPU: ctest runs this.
#include "source/components/lighting/lights/LightCull.h"
#include "source/components/lighting/lights/LightRange.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <limits>

namespace {

  using Vec3 = std::array<float, 3>;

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

  // A small deterministic generator, so a failure reproduces
  class Random
  {
  public:
    // A value in [low, high)
    float next(const float low,
               const float high)
    {
      m_state = m_state * 6364136223846793005ULL + 1442695040888963407ULL;
      const auto bits = static_cast<uint32_t>(m_state >> 40);

      return low + (high - low) * (static_cast<float>(bits) / 16777216.0f);
    }

    Vec3 nextPoint(const float low,
                   const float high)
    {
      return { next(low, high), next(low, high), next(low, high) };
    }

  private:
    uint64_t m_state = 12345;
  };

  void testRangeSquared()
  {
    check(vke::cullRangeSquared(0.0f) == std::numeric_limits<float>::max(), "no range gets the largest value");
    check(vke::cullRangeSquared(-1.0f) == std::numeric_limits<float>::max(), "a negative range counts as none");
    check(vke::cullRangeSquared(10.0f) == 100.0f, "a range is squared");
  }

  void testOutOfRange()
  {
    const vke::LightCullEntry unlimited { { 1.0f, 2.0f, 3.0f }, vke::cullRangeSquared(0.0f) };

    for (const float far : { 1.0f, 1e3f, 1e9f })
    {
      check(!vke::outOfRange(unlimited, { far, far, far }), "a light with no range reaches everywhere");
    }

    const vke::LightCullEntry ranged { { 0.0f, 0.0f, 0.0f }, vke::cullRangeSquared(10.0f) };

    check(!vke::outOfRange(ranged, { 0.0f, 0.0f, 0.0f }), "in range at the light");
    check(!vke::outOfRange(ranged, { 9.9f, 0.0f, 0.0f }), "in range just inside");
    check(vke::outOfRange(ranged, { 10.0f, 0.0f, 0.0f }), "out of range at the range, as the attenuation is 0 there");
    check(vke::outOfRange(ranged, { 7.2f, 7.2f, 0.0f }), "out of range diagonally");

    // The cull agrees with the attenuation: a light is culled exactly when it contributes nothing
    Random random;
    int compared = 0;

    for (int i = 0; i < 20000; ++i)
    {
      const float range = random.next(0.5f, 50.0f);
      const vke::LightCullEntry light { random.nextPoint(-20.0f, 20.0f), vke::cullRangeSquared(range) };
      const Vec3 position = random.nextPoint(-40.0f, 40.0f);
      const float distance = std::sqrt(vke::distanceSquared(light.position, position));

      // Skip the rounding band at the range itself, where the squared and unsquared tests may differ in the last bit
      if (std::abs(distance - range) < range * 1e-4f)
      {
        continue;
      }

      ++compared;
      const bool attenuated = vke::lightAttenuation(range, distance) == 0.0f;

      if (vke::outOfRange(light, position) != attenuated)
      {
        check(false, "outOfRange agrees with lightAttenuation being zero");
        return;
      }
    }

    check(compared > 10000, "enough samples compared the cull with the attenuation");
  }

  void testNearBox()
  {
    const vke::LightCullEntry light { { 0.0f, 0.0f, 0.0f }, vke::cullRangeSquared(10.0f) };

    check(vke::nearBox(light, { -1.0f, -1.0f, -1.0f }, { 1.0f, 1.0f, 1.0f }), "a light inside the box is near it");
    check(vke::nearBox(light, { 9.0f, -1.0f, -1.0f }, { 20.0f, 1.0f, 1.0f }), "a box whose face is inside the range is near");
    check(!vke::nearBox(light, { 11.0f, -1.0f, -1.0f }, { 20.0f, 1.0f, 1.0f }), "a box beyond the range is not near");
    check(!vke::nearBox(light, { 8.0f, 8.0f, -1.0f }, { 20.0f, 20.0f, 1.0f }), "a box whose nearest corner is beyond the range is not near");
    check(vke::nearBox({ { 0.0f, 0.0f, 0.0f }, vke::cullRangeSquared(0.0f) }, { 1e6f, 1e6f, 1e6f }, { 1e6f, 1e6f, 1e6f }),
          "a light with no range is near any box");
  }

  // The property the shader relies on: the box around a subgroup's fragments never rejects a light that reaches one of
  // them, so culling by the box and then testing each fragment gives the same lights as testing each fragment alone.
  void testBoxIsConservative()
  {
    Random random;
    int reached = 0;
    int rejected = 0;

    for (int trial = 0; trial < 4000; ++trial)
    {
      // The box of a small group of fragments, as subgroupMin and subgroupMax would take it
      const Vec3 center = random.nextPoint(-30.0f, 30.0f);
      Vec3 boxMin = center;
      Vec3 boxMax = center;
      std::array<Vec3, 32> fragments {};

      for (auto& fragment : fragments)
      {
        fragment = { center[0] + random.next(-3.0f, 3.0f), center[1] + random.next(-3.0f, 3.0f), center[2] + random.next(-3.0f, 3.0f) };

        for (size_t axis = 0; axis < 3; ++axis)
        {
          boxMin[axis] = std::min(boxMin[axis], fragment[axis]);
          boxMax[axis] = std::max(boxMax[axis], fragment[axis]);
        }
      }

      for (int l = 0; l < 8; ++l)
      {
        const float range = l == 0 ? 0.0f : random.next(0.5f, 25.0f);
        const vke::LightCullEntry light { random.nextPoint(-40.0f, 40.0f), vke::cullRangeSquared(range) };
        const bool near = vke::nearBox(light, boxMin, boxMax);
        bool anyReached = false;

        for (const auto& fragment : fragments)
        {
          anyReached = anyReached || !vke::outOfRange(light, fragment);
        }

        if (anyReached && !near)
        {
          check(false, "the box never rejects a light that reaches one of its fragments");
          return;
        }

        reached += anyReached ? 1 : 0;
        rejected += near ? 0 : 1;
      }
    }

    check(true, "the box never rejects a light that reaches one of its fragments");
    // A vacuous pass would prove nothing: both outcomes must occur
    check(reached > 100, "some lights reach the fragments");
    check(rejected > 100, "some lights are rejected by the box");
  }

} // namespace

int main()
{
  testRangeSquared();
  testOutOfRange();
  testNearBox();
  testBoxIsConservative();

  std::cout << g_checks << " checks, " << g_failures << " failures\n";

  return g_failures == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
