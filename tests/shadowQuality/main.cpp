// Headless checks of the shadow quality settings (ShadowQuality.h, LightingDetail.h). No engine, no GPU: ctest runs
// this.
#include "source/components/lighting/LightingDetail.h"
#include "source/components/lighting/lights/ShadowQuality.h"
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

  // Device limits of 16384 for 2D images and cube faces
  bool isValid(const vke::ShadowQuality& quality)
  {
    return vke::isValidShadowQuality(quality, 16384, 16384);
  }

  void testDefaults()
  {
    constexpr vke::ShadowQuality byDefault;

    check(byDefault.pointMapSize == 1024 && byDefault.spotMapSize == 1024 && byDefault.directionalMapSize == 2048,
          "the default sizes");
    check(byDefault.maxCascades == 4 && byDefault.filterSamples == 16 && byDefault.minCasterTexels == 0.0f,
          "the default cascades, samples and caster size");
    check(isValid(byDefault), "the defaults are valid");
    check(vke::isValidShadowQuality(byDefault, 4096, 4096), "and on a device with the smallest image limits");
  }

  void testSizes()
  {
    check(vke::isValidShadowMapSize(128, 16384) && vke::isValidShadowMapSize(8192, 16384), "128 and 8192 are sizes");
    check(!vke::isValidShadowMapSize(64, 16384) && !vke::isValidShadowMapSize(16384, 16384), "64 and 16384 are not");
    check(!vke::isValidShadowMapSize(1000, 16384) && !vke::isValidShadowMapSize(0, 16384), "only powers of two");
    check(!vke::isValidShadowMapSize(8192, 4096), "none past the device's limit");

    check(!vke::isValidShadowQuality({ .pointMapSize = 8192 }, 16384, 4096), "point maps go by the cube limit");
    check(vke::isValidShadowQuality({ .spotMapSize = 8192 }, 16384, 4096), "spot maps do not");
    check(!vke::isValidShadowQuality({ .spotMapSize = 8192 }, 4096, 16384), "but by the 2D limit");
    check(!vke::isValidShadowQuality({ .directionalMapSize = 8192 }, 4096, 16384), "as the directional maps do");
  }

  void testOtherSettings()
  {
    check(isValid({ .maxCascades = 1 }) && !isValid({ .maxCascades = 0 }) && !isValid({ .maxCascades = 5 }),
          "1 to 4 cascades");
    check(isValid({ .filterSamples = 1 }) && isValid({ .filterSamples = 4 }) && isValid({ .filterSamples = 16 }),
          "1, 4 or 16 samples");
    check(!isValid({ .filterSamples = 0 }) && !isValid({ .filterSamples = 8 }), "no other sample count");
    check(isValid({ .minCasterTexels = 64.0f }) && !isValid({ .minCasterTexels = 65.0f }) &&
          !isValid({ .minCasterTexels = -1.0f }), "0 to 64 caster texels");
    check(!isValid({ .minCasterTexels = std::numeric_limits<float>::quiet_NaN() }), "not NaN");
    check(vke::isValidLightingDetail(vke::LightingDetail::full) &&
          vke::isValidLightingDetail(vke::LightingDetail::noSpecular), "both details");
    check(!vke::isValidLightingDetail(static_cast<vke::LightingDetail>(2)), "no other detail");
  }

  void testSampledRadius()
  {
    check(vke::sampledShadowFilterRadius(2.5f, 1) == 0.0f, "1 sample takes no disc");
    check(vke::sampledShadowFilterRadius(2.5f, 4) == 2.5f && vke::sampledShadowFilterRadius(2.5f, 16) == 2.5f,
          "4 and 16 keep the light's radius");
  }

  // A cube with this side whose nearest corner is at corner
  vke::AABB cube(const float side,
                 const glm::vec3& corner = glm::vec3(0.0f))
  {
    return { corner, corner + glm::vec3(side) };
  }

  void testDirectionalCasters()
  {
    // A diagonal of sqrt(3), against texels of 0.1
    check(vke::isSmallShadowCaster(cube(1.0f), 0.1f, 18.0f), "smaller than 18 texels");
    check(!vke::isSmallShadowCaster(cube(1.0f), 0.1f, 17.0f), "not smaller than 17");
    check(!vke::isSmallShadowCaster(cube(1e-6f), 0.1f, 0.0f), "with 0 nothing is small");
    check(!vke::isSmallShadowCaster({}, 0.1f, 64.0f), "nor is a box of unknown size");

    const vke::AABB everything { glm::vec3(-std::numeric_limits<float>::max()),
                                 glm::vec3(std::numeric_limits<float>::max()) };
    check(!vke::isSmallShadowCaster(everything, 0.1f, 64.0f), "nor an unbounded one");
  }

  void testPerspectiveCasters()
  {
    const glm::vec3 light(0.0f);
    constexpr float texelPerDepth = 2.0f / 1024.0f;
    constexpr glm::vec3 nearby(10.0f, 0.0f, 0.0f);
    constexpr glm::vec3 distant(1000.0f, 0.0f, 0.0f);

    // At 10 units a texel is 0.0195 wide, so a diagonal of 0.173 covers 8.9 of them
    check(!vke::isSmallShadowCaster(cube(0.1f, nearby), light, texelPerDepth, 4.0f), "a near caster is drawn");
    check(vke::isSmallShadowCaster(cube(0.1f, distant), light, texelPerDepth, 4.0f), "the same far away is not");
    check(!vke::isSmallShadowCaster(cube(100.0f, distant), light, texelPerDepth, 4.0f), "a large far one is");
    check(!vke::isSmallShadowCaster(cube(0.1f, glm::vec3(-0.05f)), light, texelPerDepth, 4.0f),
          "one around the light is drawn");
    check(!vke::isSmallShadowCaster(cube(0.1f, distant), light, texelPerDepth, 0.0f), "with 0 all are");
  }

} // namespace

int main()
{
  testDefaults();
  testSizes();
  testOtherSettings();
  testSampledRadius();
  testDirectionalCasters();
  testPerspectiveCasters();

  std::cout << g_checks << " checks, " << g_failures << " failures\n";

  return g_failures == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
