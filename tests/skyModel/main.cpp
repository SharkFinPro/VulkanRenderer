// Headless checks of the sky: SkyModel.glsl, compiled here as C++, against the settings, uniform block and gradient of
// Sky.h, the disc, the stars, and the settings rules and defaults. No engine, no GPU: ctest runs this.
#include "components/renderingManager/Sky.h"
#include <glm/common.hpp>
#include <glm/exponential.hpp>
#include <glm/geometric.hpp>
#include <glm/integer.hpp>
#include <glm/trigonometric.hpp>
#include <glm/vec2.hpp>
#include <glm/vec3.hpp>
#include <glm/vec4.hpp>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <limits>
#include <random>
#include <string>

namespace shader {

  using namespace glm;

#include "../../source/shaders/common/SkyModel.glsl"
#include "../../source/shaders/common/SrgbTransfer.glsl"
#include "SceneColor.inl"

  // The uniform block of Sky.glsl
  SkyParams sky;

#include "SkyColor.inl"

} // namespace shader

// Renderer3D uploads a SkyUniform where the shaders read a SkyParams
static_assert(sizeof(shader::SkyParams) == sizeof(vke::SkyUniform)
              && offsetof(shader::SkyParams, zenith) == offsetof(vke::SkyUniform, zenith)
              && offsetof(shader::SkyParams, horizon) == offsetof(vke::SkyUniform, horizon)
              && offsetof(shader::SkyParams, ground) == offsetof(vke::SkyUniform, ground)
              && offsetof(shader::SkyParams, disc) == offsetof(vke::SkyUniform, disc)
              && offsetof(shader::SkyParams, discColor) == offsetof(vke::SkyUniform, discColor)
              && offsetof(shader::SkyParams, discGlow) == offsetof(vke::SkyUniform, discGlow));

namespace {

  using namespace vke;
  using glm::vec3;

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

  bool near(const vec3& a,
            const vec3& b,
            const float tolerance = 1e-5f)
  {
    return glm::distance(a, b) <= tolerance;
  }

  // What the shaders show for the settings
  vec3 shown(const SkySettings& settings,
             const vec3& direction)
  {
    const SkyUniform uniform = skyUniform(settings);
    shader::SkyParams params;
    std::memcpy(&params, &uniform, sizeof(params));

    return shader::skyRadiance(params, direction);
  }

  vec3 randomDirection(std::mt19937& generator)
  {
    std::normal_distribution<float> normal;

    return glm::normalize(vec3(normal(generator), normal(generator), normal(generator)));
  }

  // A unit direction the given angle away from the disc
  vec3 besideDisc(const SkySettings& settings,
                  const float degrees)
  {
    const vec3 center = glm::normalize(settings.disc.direction);
    const vec3 side = glm::normalize(glm::cross(center, vec3(0.3f, 0.5f, -0.8f)));

    return center * std::cos(glm::radians(degrees)) + side * std::sin(glm::radians(degrees));
  }

  // The fixed sky the shaders had before it could be set
  void testDefaults()
  {
    const vec3 horizon = vec3(230.0f, 242.0f, 255.0f) / 255.0f;
    const vec3 zenith = vec3(30.0f, 125.0f, 200.0f) / 255.0f;
    const SkySettings settings;
    std::mt19937 generator(1);
    bool same = true;

    for (int i = 0; i < 1000; ++i)
    {
      const vec3 direction = randomDirection(generator);
      const vec3 expected = glm::mix(zenith, horizon, std::pow(1.0f - std::fabs(direction.y), 6.0f));

      same = same && near(shown(settings, direction * 3.0f), expected);
    }

    check(same, "the defaults are the blue gradient, the same above and below the horizon");
    check(isValidSkySettings(settings), "the defaults are valid");
  }

  void testGradient()
  {
    SkySettings settings;
    settings.zenithColor = { 0.1f, 0.2f, 0.3f };
    settings.horizonColor = { 0.9f, 0.5f, 4.0f };
    settings.groundColor = { 0.0f, 0.7f, 0.05f };
    settings.horizonFalloff = 2.5f;

    check(near(shown(settings, { 0.0f, 1.0f, 0.0f }), settings.zenithColor), "straight up is the zenith color");
    check(near(shown(settings, { 0.0f, -1.0f, 0.0f }), settings.groundColor), "straight down is the ground color");
    check(near(shown(settings, { 0.6f, 0.0f, 0.8f }), settings.horizonColor), "eye level is the horizon color");

    std::mt19937 generator(2);
    bool mirrored = true;

    for (int i = 0; i < 1000; ++i)
    {
      const vec3 direction = randomDirection(generator);

      mirrored = mirrored && near(shown(settings, direction), skyGradient(settings, direction));
    }

    check(mirrored, "the C++ gradient is the shader's");
  }

  // A normalized vertical can have a y just past 1, whose power would be NaN
  void testVertical()
  {
    SkySettings settings;
    settings.horizonFalloff = 2.5f; // A whole power of a negative number is no NaN
    const float past = std::nextafter(1.0f, 2.0f);
    const SkyUniform uniform = skyUniform(settings);
    shader::SkyParams params;
    std::memcpy(&params, &uniform, sizeof(params));

    check(near(shader::skyGradient(params, { 0.0f, past, 0.0f }), settings.zenithColor)
          && near(skyGradient(settings, { 0.0f, past, 0.0f }), settings.zenithColor), "no NaN straight up");
  }

  // Sky.glsl converts the finished sky, so the linear space shows what the display space does
  void testLinearColors()
  {
    SkySettings settings;
    settings.disc.enabled = true;
    settings.disc.glowIntensity = 0.3f;
    settings.stars.enabled = true;

    shader::lightsInLinearSpace = true;
    const SkyUniform uniform = skyUniform(settings);
    std::memcpy(&shader::sky, &uniform, sizeof(uniform));
    bool same = true;

    for (const float y : { -0.9f, -0.2f, 0.0f, 0.1f, 0.3f, 0.6f })
    {
      const vec3 direction = glm::normalize(vec3(0.8f, y, 0.1f));
      same = same && near(shader::srgbFromLinear(shader::skyColor(direction)), shown(settings, direction), 1e-4f);
    }

    check(same, "the linear sky shows the colors of the display space, also between two of them");

    settings.disc.enabled = settings.stars.enabled = false;
    settings.zenithColor = { 4.0f, 2.0f, 0.0f };
    const SkyUniform bright = skyUniform(settings);
    std::memcpy(&shader::sky, &bright, sizeof(bright));
    check(near(shader::skyColor({ 0.0f, 1.0f, 0.0f }), settings.zenithColor), "past white each channel keeps its value");

    shader::lightsInLinearSpace = false;
    const vec3 direction = glm::normalize(vec3(0.8f, 0.3f, 0.1f));
    check(shader::skyColor(direction) == shown(settings, direction), "the display space converts nothing");
  }

  void testDisc()
  {
    SkySettings settings;
    settings.disc = { .enabled = true, .direction = { 2.0f, 3.0f, -1.0f }, .color = { 5.0f, 0.5f, 0.0f },
                      .angularRadiusDegrees = 0.25f };

    for (const float radius : { 0.25f, 5.0f, 90.0f })
    {
      settings.disc.angularRadiusDegrees = radius;

      const vec3 outside = besideDisc(settings, radius * 1.01f);

      check(near(shown(settings, besideDisc(settings, 0.0f)), settings.disc.color)
            && near(shown(settings, besideDisc(settings, radius * 0.85f)), settings.disc.color), "the disc's color");
      check(near(shown(settings, outside), skyGradient(settings, outside)),
            "the sky just past the disc's edge");
      // 0.15 degrees is a chord of 0.0026, more than the edge of a large disc
      check(radius < 1.0f || near(shown(settings, besideDisc(settings, radius - 0.15f)), settings.disc.color),
            "a large disc is as sharp as a small one");
    }
  }

  void testGlow()
  {
    SkySettings settings;
    settings.disc = { .enabled = true, .direction = { 0.0f, 1.0f, 1.0f }, .color = { 1.0f, 0.5f, 0.25f },
                      .glowIntensity = 2.0f, .glowFalloff = 8.0f };

    const vec3 beside = besideDisc(settings, 30.0f);
    const vec3 behind = besideDisc(settings, 120.0f);
    const vec3 glow = settings.disc.color * 2.0f * std::pow(std::cos(glm::radians(30.0f)), 8.0f);

    check(near(shown(settings, beside), skyGradient(settings, beside) + glow, 1e-4f),
          "the glow around the disc");
    check(near(shown(settings, behind), skyGradient(settings, behind)), "no glow on the other side of the sky");
    check(near(shown(settings, besideDisc(settings, 0.0f)), settings.disc.color), "no glow over the disc");

    settings.disc.enabled = false;
    check(near(shown(settings, beside), skyGradient(settings, beside)), "a disc that is off has no glow");
  }

  // The share of the sphere that shows a star
  double starShare(const float density)
  {
    constexpr int samples = 400000;
    std::mt19937 generator(3);
    int lit = 0;
    bool bounded = true;

    for (int i = 0; i < samples; ++i)
    {
      const float star = shader::skyStar(randomDirection(generator), density);

      lit += star > 0.0f ? 1 : 0;
      bounded = bounded && star >= 0.0f && star <= 1.0f;
    }

    check(bounded, "a star's brightness is in [0, 1]");

    return static_cast<double>(lit) / samples;
  }

  void testStarDensity()
  {
    // Every cell's star covers a cap of a quarter of its squared chord
    const double full = 6.0 * shader::skyStarCells * shader::skyStarCells * shader::skyStarRadius
      * shader::skyStarRadius / 4.0;

    check(starShare(0.0f) == 0.0, "no stars at density 0");
    check(std::fabs(starShare(1.0f) / full - 1.0) < 0.05, "a star in every cell at density 1");
    check(std::fabs(starShare(0.25f) / full - 0.25) < 0.03, "a star in a quarter of the cells at density 0.25");
  }

  // A star cut off by its cell's border would jump from bright to dark between two near directions
  void testStarsAreWhole()
  {
    constexpr int steps = 300000;
    const float step = shader::skyStarRadius / 50.0f;
    std::mt19937 generator(4);
    float largest = 0.0f;

    for (int circle = 0; circle < 8; ++circle)
    {
      const vec3 u = randomDirection(generator);
      const vec3 v = glm::normalize(glm::cross(u, randomDirection(generator)));
      float previous = shader::skyStar(u, 1.0f);

      for (int i = 1; i < steps; ++i)
      {
        const float angle = step * static_cast<float>(i);
        const float star = shader::skyStar(glm::normalize(u * std::cos(angle) + v * std::sin(angle)), 1.0f);

        largest = std::max(largest, std::fabs(star - previous));
        previous = star;
      }
    }

    // The steepest a star falls is 1.5 per radius, so 0.03 a step
    check(largest > 0.01f && largest < 0.05f, "no star is cut by its cell");
  }

  void testStarsInTheSky()
  {
    SkySettings settings;
    settings.stars = { .enabled = true, .intensity = 3.0f, .density = 1.0f };

    std::mt19937 generator(5);
    bool added = true;
    bool hidden = true;
    bool off = true;

    for (int i = 0; i < 20000; ++i)
    {
      const vec3 direction = randomDirection(generator);
      const vec3 gradient = skyGradient(settings, direction);

      settings.stars.enabled = true;
      settings.disc.enabled = false;
      // Normalizing the direction again moves it by a rounding error, which a star's steep edge magnifies
      added = added && near(shown(settings, direction), gradient + 3.0f * shader::skyStar(direction, 1.0f), 5e-3f);

      settings.disc = { .enabled = true, .direction = direction };
      hidden = hidden && near(shown(settings, direction), settings.disc.color);

      settings.stars.enabled = false;
      settings.disc.enabled = false;
      off = off && near(shown(settings, direction), gradient);
    }

    check(added, "the stars add their intensity to the gradient");
    check(hidden, "the disc hides the stars behind it");
    check(off, "no stars while they are off");
  }

  void testUniform()
  {
    SkySettings settings;
    settings.disc.direction = { 0.0f, 1e-30f, 0.0f };
    check(near(vec3(skyUniform(settings).disc), { 0.0f, 1.0f, 0.0f }), "a tiny direction is normalized");

    settings.disc.direction = { 0.0f, 0.0f, std::numeric_limits<float>::max() };
    check(near(vec3(skyUniform(settings).disc), { 0.0f, 0.0f, 1.0f }), "and a huge one");

    const SkyUniform off = skyUniform(settings);
    check(off.disc.w == 0.0f && off.horizon.w == 0.0f, "off by default");

    settings.disc.enabled = true;
    settings.disc.angularRadiusDegrees = std::numeric_limits<float>::min();
    check(isValidSkySettings(settings) && skyUniform(settings).disc.w > 0.0f, "a disc that is on has a radius");
  }

  // Each value at its lowest and highest allowed, and refused just outside them, infinite and NaN
  struct Limits {
    const char* name;
    float& (*value)(SkySettings&);
    float low;
    float high;
    bool lowAllowed;
  };

  void testLimits(const Limits& limits)
  {
    constexpr float infinity = std::numeric_limits<float>::infinity();

    const auto valid = [&limits](const float value) {
      SkySettings settings;
      limits.value(settings) = value;

      return isValidSkySettings(settings);
    };

    check(valid(limits.low) == limits.lowAllowed && valid(limits.high), std::string(limits.name) + " at its limits");
    check(!valid(std::nextafter(limits.low, -infinity)) && !valid(std::nextafter(limits.high, infinity)),
          std::string(limits.name) + " outside its limits");
    check(!valid(infinity) && !valid(std::numeric_limits<float>::quiet_NaN()),
          std::string(limits.name) + " infinite or NaN");
  }

  void testValidation()
  {
    const std::array limits {
      Limits { "zenith color", [](SkySettings& s) -> float& { return s.zenithColor.x; }, 0.0f, s_maxSkyColor, true },
      Limits { "horizon color", [](SkySettings& s) -> float& { return s.horizonColor.y; }, 0.0f, s_maxSkyColor, true },
      Limits { "ground color", [](SkySettings& s) -> float& { return s.groundColor.z; }, 0.0f, s_maxSkyColor, true },
      Limits { "horizon falloff", [](SkySettings& s) -> float& { return s.horizonFalloff; },
               s_minSkyHorizonFalloff, s_maxSkyHorizonFalloff, true },
      Limits { "disc color", [](SkySettings& s) -> float& { return s.disc.color.x; }, 0.0f, s_maxSkyColor, true },
      Limits { "disc radius", [](SkySettings& s) -> float& { return s.disc.angularRadiusDegrees; }, 0.0f,
               s_maxSkyDiscRadius, false },
      Limits { "glow intensity", [](SkySettings& s) -> float& { return s.disc.glowIntensity; }, 0.0f,
               s_maxSkyGlowIntensity, true },
      Limits { "glow falloff", [](SkySettings& s) -> float& { return s.disc.glowFalloff; }, 1.0f, s_maxSkyGlowFalloff,
               true },
      Limits { "star intensity", [](SkySettings& s) -> float& { return s.stars.intensity; }, 0.0f, s_maxSkyColor,
               true },
      Limits { "star density", [](SkySettings& s) -> float& { return s.stars.density; }, 0.0f, 1.0f, true }
    };

    for (const Limits& limit : limits)
    {
      testLimits(limit);
    }

    SkySettings settings;
    settings.disc.direction = vec3(0.0f);
    check(!isValidSkySettings(settings), "a disc direction of zero");

    settings.disc.direction = { 0.0f, std::numeric_limits<float>::infinity(), 0.0f };
    check(!isValidSkySettings(settings), "an infinite disc direction");
  }

  // The brightest settings still fit the half float scene image
  void testBrightest()
  {
    SkySettings settings;
    settings.horizonColor = settings.zenithColor = settings.groundColor = vec3(s_maxSkyColor);
    settings.disc = { .enabled = true, .color = vec3(s_maxSkyColor), .glowIntensity = s_maxSkyGlowIntensity,
                      .glowFalloff = 1.0f };
    settings.stars = { .enabled = true, .intensity = s_maxSkyColor, .density = 1.0f };

    check(shown(settings, besideDisc(settings, 1.1f)).x + s_maxSkyColor < 65504.0f, "no sky overflows a half float");
  }

} // namespace

int main()
{
  testDefaults();
  testGradient();
  testVertical();
  testLinearColors();
  testDisc();
  testGlow();
  testStarDensity();
  testStarsAreWhole();
  testStarsInTheSky();
  testUniform();
  testValidation();
  testBrightest();

  std::cout << (g_checks - g_failures) << "/" << g_checks << " checks passed\n";

  return g_failures == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
