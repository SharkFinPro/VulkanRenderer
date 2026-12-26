// Headless checks of the light cull math (LightCull.h), which mirrors the fog's light cull.
// No engine, no GPU: ctest runs this.
#include "source/components/lighting/lights/LightCull.h"
#include "source/components/lighting/lights/LightRange.h"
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

} // namespace

int main()
{
  testRangeSquared();
  testOutOfRange();

  std::cout << g_checks << " checks, " << g_failures << " failures\n";

  return g_failures == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
