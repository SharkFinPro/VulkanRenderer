// Headless check of the light cull math (LightCull.h): the squared range of the cull entries the ray tracing hit shader
// reads must reach exactly as far as the attenuation (LightRange.h). No engine, no GPU: ctest runs this.
#include "source/components/lighting/lights/LightCull.h"
#include "source/components/lighting/lights/LightRange.h"
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <limits>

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

  private:
    uint64_t m_state = 12345;
  };

  void testRangeSquared()
  {
    check(vke::cullRangeSquared(0.0f) == std::numeric_limits<float>::max(), "no range gets the largest value");
    check(vke::cullRangeSquared(-1.0f) == std::numeric_limits<float>::max(), "a negative range counts as none");
    check(vke::cullRangeSquared(10.0f) == 100.0f, "a range is squared");
  }

  // A light is culled exactly when it contributes nothing
  void testAgreement()
  {
    Random random;
    int compared = 0;

    for (int i = 0; i < 20000; ++i)
    {
      const float range = random.next(0.5f, 50.0f);
      const float distance = random.next(0.0f, 60.0f);

      // Skip the rounding band at the range itself, where the squared and unsquared tests may differ in the last bit
      if (std::abs(distance - range) < range * 1e-4f)
      {
        continue;
      }

      ++compared;
      const bool attenuated = vke::lightAttenuation(range, distance) == 0.0f;

      if ((distance * distance >= vke::cullRangeSquared(range)) != attenuated)
      {
        check(false, "the squared range agrees with lightAttenuation being zero");
        return;
      }
    }

    check(compared > 10000, "enough samples compared the cull with the attenuation");
  }

} // namespace

int main()
{
  testRangeSquared();
  testAgreement();

  std::cout << g_checks << " checks, " << g_failures << " failures\n";

  return g_failures == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
