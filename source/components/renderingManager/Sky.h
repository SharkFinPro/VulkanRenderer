#ifndef VKE_SKY_H
#define VKE_SKY_H

#include "utilities/LightingSpace.h"
#include <glm/common.hpp>
#include <glm/ext/vector_double3.hpp>
#include <glm/geometric.hpp>
#include <glm/trigonometric.hpp>
#include <glm/vec3.hpp>
#include <glm/vec4.hpp>
#include <algorithm>
#include <cmath>
#include <cstddef>

// A view's sky: what the application sets, and the uniform block and gradient that shaders/common/SkyModel.glsl
// mirrors. Free of Vulkan, so the sky and fog headless tests compile it alone.
namespace vke {

  // A sun or a moon. It is only drawn: a light that seems to come from it is a DirectionalLight of the application's,
  // whose direction is the opposite one.
  struct SkyDiscSettings {
    bool enabled = false;
    // From the eye toward the disc, of any length but 0
    glm::vec3 direction { 0.0f, 1.0f, 0.0f };
    glm::vec3 color { 1.0f, 1.0f, 1.0f };
    // From its center to its edge, in (0, s_maxSkyDiscRadius]. The real sun and moon are about a quarter of a degree.
    float angularRadiusDegrees = 1.0f;
    // The glow around the disc: color * glowIntensity at its center, times the cosine of the angle from it to the power
    // glowFalloff. The intensity is in [0, s_maxSkyGlowIntensity], the falloff in [1, s_maxSkyGlowFalloff]: around 10 it fills much of the sky, around 1000 it hugs the disc.
    float glowIntensity = 0.0f;
    float glowFalloff = 200.0f;
  };

  // White points fixed in world space, added to the gradient and hidden by the disc
  struct SkyStarSettings {
    bool enabled = false;
    // The brightness of the brightest star; most are far fainter
    float intensity = 1.0f;
    // The share of about 100000 places over the whole sphere that hold a star, in [0, 1]
    float density = 0.05f;
  };

  // The defaults are a clear day. Colors are scene colors, as an object's lit color is: with the default post
  // processing a value from 0 to 1 is what the screen shows, and brighter ones clip, or feed the bloom and the
  // tonemapping. The stars and the disc cover the whole sphere, also below the horizon where a scene has no ground.
  struct SkySettings {
    // Straight up
    glm::vec3 zenithColor = glm::vec3(30.0f, 125.0f, 200.0f) / 255.0f;
    // All around at eye level
    glm::vec3 horizonColor = glm::vec3(230.0f, 242.0f, 255.0f) / 255.0f;
    // Straight down
    glm::vec3 groundColor = glm::vec3(30.0f, 125.0f, 200.0f) / 255.0f;
    // How fast the horizon color fades above and below eye level, in [s_minSkyHorizonFalloff,
    // s_maxSkyHorizonFalloff]; larger is a thinner band
    float horizonFalloff = 6.0f;
    SkyDiscSettings disc;
    SkyStarSettings stars;
  };

  // With the glow's limit, keeps the brightest sum within a half float image
  inline constexpr float s_maxSkyColor = 1000.0f;
  // Well above the denormals a GPU may take for 0, whose power of 0 is undefined
  inline constexpr float s_minSkyHorizonFalloff = 0.01f;
  inline constexpr float s_maxSkyHorizonFalloff = 1000.0f;
  inline constexpr float s_maxSkyDiscRadius = 90.0f;
  inline constexpr float s_maxSkyGlowIntensity = 10.0f;
  inline constexpr float s_maxSkyGlowFalloff = 10000.0f;

  // The comparisons are written so that NaN fails them
  [[nodiscard]] inline bool isValidSkyColor(const glm::vec3& color)
  {
    const auto valid = [](const float value) { return value >= 0.0f && value <= s_maxSkyColor; };

    return valid(color.x) && valid(color.y) && valid(color.z);
  }

  [[nodiscard]] inline bool isValidSkyDirection(const glm::vec3& direction)
  {
    return std::isfinite(direction.x) && std::isfinite(direction.y) && std::isfinite(direction.z)
      && (direction.x != 0.0f || direction.y != 0.0f || direction.z != 0.0f);
  }

  [[nodiscard]] inline bool isValidSkyDiscSettings(const SkyDiscSettings& disc)
  {
    return isValidSkyDirection(disc.direction) && isValidSkyColor(disc.color)
      && disc.angularRadiusDegrees > 0.0f && disc.angularRadiusDegrees <= s_maxSkyDiscRadius
      && disc.glowIntensity >= 0.0f && disc.glowIntensity <= s_maxSkyGlowIntensity
      && disc.glowFalloff >= 1.0f && disc.glowFalloff <= s_maxSkyGlowFalloff;
  }

  [[nodiscard]] inline bool isValidSkyStarSettings(const SkyStarSettings& stars)
  {
    return stars.intensity >= 0.0f && stars.intensity <= s_maxSkyColor && stars.density >= 0.0f
      && stars.density <= 1.0f;
  }

  // Every value finite and in the range its comment gives, also those of a disc or stars that are off
  [[nodiscard]] inline bool isValidSkySettings(const SkySettings& sky)
  {
    return isValidSkyColor(sky.zenithColor) && isValidSkyColor(sky.horizonColor) && isValidSkyColor(sky.groundColor)
      && sky.horizonFalloff >= s_minSkyHorizonFalloff && sky.horizonFalloff <= s_maxSkyHorizonFalloff
      && isValidSkyDiscSettings(sky.disc) && isValidSkyStarSettings(sky.stars);
  }

  // The SkyParams block of shaders/common/SkyModel.glsl
  struct SkyUniform {
    glm::vec4 zenith;    // Color, horizon falloff
    glm::vec4 horizon;   // Color, star intensity (0 = none)
    glm::vec4 ground;    // Color, star density
    glm::vec4 disc;      // Unit direction, radius as a chord of the unit sphere (0 = none)
    glm::vec4 discColor; // Color, glow intensity
    glm::vec4 discGlow;  // Glow falloff, 0
  };

  static_assert(sizeof(SkyUniform) == 96 && offsetof(SkyUniform, horizon) == 16 && offsetof(SkyUniform, ground) == 32
                && offsetof(SkyUniform, disc) == 48 && offsetof(SkyUniform, discColor) == 64
                && offsetof(SkyUniform, discGlow) == 80);

  // The settings with their colors as the scene of the lighting space holds them. The intensities are linear factors.
  [[nodiscard]] inline SkySettings sceneSky(const SkySettings& sky,
                                            const LightingSpace space)
  {
    SkySettings scene = sky;
    scene.zenithColor = sceneColor(sky.zenithColor, space);
    scene.horizonColor = sceneColor(sky.horizonColor, space);
    scene.groundColor = sceneColor(sky.groundColor, space);
    scene.disc.color = sceneColor(sky.disc.color, space);

    return scene;
  }

  // For valid settings
  [[nodiscard]] inline SkyUniform skyUniform(const SkySettings& settings,
                                             const LightingSpace space)
  {
    const SkySettings sky = sceneSky(settings, space);

    // In double no finite float direction underflows or overflows
    const glm::vec3 discDirection(glm::normalize(glm::dvec3(sky.disc.direction)));
    // Never 0 for a disc that is on, which the shader takes for none
    const float discRadius = std::max(2.0f * std::sin(0.5f * glm::radians(sky.disc.angularRadiusDegrees)), 1e-6f);

    return {
      .zenith = glm::vec4(sky.zenithColor, sky.horizonFalloff),
      .horizon = glm::vec4(sky.horizonColor, sky.stars.enabled ? sky.stars.intensity : 0.0f),
      .ground = glm::vec4(sky.groundColor, sky.stars.density),
      .disc = glm::vec4(discDirection, sky.disc.enabled ? discRadius : 0.0f),
      .discColor = glm::vec4(sky.disc.color, sky.disc.glowIntensity),
      .discGlow = glm::vec4(sky.disc.glowFalloff, 0.0f, 0.0f, 0.0f)
    };
  }

  // The sky without its disc and stars in a unit direction: skyGradient of shaders/common/SkyModel.glsl
  [[nodiscard]] inline glm::vec3 skyGradient(const SkySettings& settings,
                                             const glm::vec3& direction,
                                             const LightingSpace space)
  {
    const SkySettings sky = sceneSky(settings, space);
    const float horizon = std::pow(std::max(1.0f - std::fabs(direction.y), 0.0f), sky.horizonFalloff);

    return glm::mix(direction.y >= 0.0f ? sky.zenithColor : sky.groundColor, sky.horizonColor, horizon);
  }

} // namespace vke

#endif //VKE_SKY_H
