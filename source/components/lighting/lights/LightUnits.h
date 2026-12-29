#ifndef VKE_LIGHTUNITS_H
#define VKE_LIGHTUNITS_H

#include "LightRange.h"
#include "LightValues.h"
#include <cmath>
#include <stdexcept>

// What a light's numbers mean, for every light type and shading path. Its shader side is
// shaders/common/LightUnits.glsl, and docs/architecture/lighting-and-shadows.md has the conversion table.
//
// color     An RGB multiplier, applied once to each of the three below.
// diffuse   D: a white matte surface facing the light shows D * color * attenuation; in general
//           albedo * D * color * attenuation * cos(angle to the light).
// ambient   A: albedo * A * color * attenuation, whatever the surface faces, and never shadowed.
// specular  S: the peak of the Phong highlight, S * color * attenuation * specular map. It is not scaled by the albedo
//           and stands for no irradiance.
// attenuation  lightAttenuation (LightRange.h): 1 for a directional light and a light without a range.
//
// The results are the values shaders write to the scene color, where 1 is full scale before exposure and tone mapping.
// In radiometric terms D stands for an irradiance of pi * D * color * attenuation on a surface facing the light: a
// Lambert BRDF (albedo / pi) fed that irradiance, times the cosine, gives exactly the matte result above.
namespace vke {

  inline constexpr float s_lightIrradiancePerIntensity = 3.14159265f;

  // The diffuse to give a light so that a white matte surface facing it, distance away, shows brightness: what a
  // directional light of that diffuse shows. range is the light's (Light::getRange, 0 for none), and 0 for a
  // directional light, which ignores any range set on it; distance and range are in world units. Ambient and specular
  // scale the same way. Smoke and foliage match it under a ranged light, but fall off by their own curve under one
  // without a range. Throws std::invalid_argument for a value that is not finite or is negative, a range
  // Light::setRange refuses, and a distance at or beyond the range, where no diffuse reaches (or so close to it that
  // the result is no finite float).
  [[nodiscard]] inline float diffuseForBrightness(const float brightness,
                                                  const float distance,
                                                  const float range)
  {
    constexpr const char* function = "diffuseForBrightness";

    requireFinite(brightness, function, "brightness");
    requireFinite(distance, function, "distance");

    if (brightness < 0.0f || distance < 0.0f)
    {
      throw std::invalid_argument("diffuseForBrightness: brightness and distance must not be negative");
    }

    if (!isValidLightRange(range, s_lightShadowNearPlane))
    {
      throw std::invalid_argument("diffuseForBrightness: the range must be 0 or finite and greater than " +
                                  lightValueText(s_lightShadowNearPlane));
    }

    const float attenuation = lightAttenuation(range, distance);
    const float diffuse = attenuation > 0.0f ? brightness / attenuation : INFINITY;

    if (!std::isfinite(diffuse))
    {
      throw std::invalid_argument("diffuseForBrightness: the distance " + lightValueText(distance) +
                                  " is out of reach of the range " + lightValueText(range));
    }

    return diffuse;
  }

} // namespace vke

#endif //VKE_LIGHTUNITS_H
