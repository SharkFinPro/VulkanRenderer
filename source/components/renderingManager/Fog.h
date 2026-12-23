#ifndef VKE_FOG_H
#define VKE_FOG_H

#include <glm/mat4x4.hpp>
#include <glm/vec3.hpp>
#include <glm/vec4.hpp>
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>

// The math of the volumetric fog (shaders/post/Fog.glsl mirrors it), free of Vulkan so the fog headless test compiles it
// alone. The froxel volume is a grid of s_fogTileSize pixel columns and s_fogSliceCount slices, spaced exponentially in
// distance from the eye between the near plane and the fog's far end.
namespace vke {

  inline constexpr uint32_t s_fogTileSize = 16;
  inline constexpr uint32_t s_fogSliceCount = 64;
  inline constexpr uint32_t s_fogGroupSize = 8;

  // Below this optical depth a step takes its first order form
  inline constexpr float s_fogThinStep = 1e-4f;

  // A light's diffuse intensity lights a surface facing it to albedo * diffuse, so the irradiance it stands for is pi
  // times that; the fog scatters the irradiance
  inline constexpr float s_fogLightIrradiance = 3.14159265f;

  // The dither of the lookup into the volume, in slices
  inline constexpr float s_fogDitherSlices = 0.5f;

  // The uniform block of the fog shaders
  struct FogUniform {
    glm::mat4 inverseProjection; // Unjittered; NDC to view space
    glm::mat4 inverseView;
    glm::vec4 albedoAnisotropy;  // Albedo, Henyey-Greenstein g
    glm::vec4 medium;            // Density, height falloff, base height, ambient intensity
    glm::vec4 range;             // Near and far end of the volume, dither frame, 0
  };

  static_assert(sizeof(FogUniform) == 176 && offsetof(FogUniform, albedoAnisotropy) == 128
                && offsetof(FogUniform, medium) == 144 && offsetof(FogUniform, range) == 160);

  struct FogGrid {
    uint32_t width = 0;
    uint32_t height = 0;
  };

  struct FogRange {
    float start = 0.0f;
    float end = 0.0f;
  };

  // The in-scatter reaching the eye and the fraction of the light behind that passes, over a path
  struct FogPath {
    glm::vec3 inScatter { 0.0f };
    float transmittance = 1.0f;
  };

  [[nodiscard]] constexpr FogGrid fogGrid(const uint32_t width,
                                          const uint32_t height)
  {
    return { (width + s_fogTileSize - 1) / s_fogTileSize, (height + s_fogTileSize - 1) / s_fogTileSize };
  }

  // From the near plane to maxDistance, cut at the far plane, and never empty
  [[nodiscard]] constexpr FogRange fogRange(const float nearPlane,
                                            const float farPlane,
                                            const float maxDistance)
  {
    return { nearPlane, std::max(std::min(maxDistance, farPlane), nearPlane * 2.0f) };
  }

  // The distance at a slice coordinate, 0 (the start) to s_fogSliceCount (the end)
  [[nodiscard]] inline float fogSliceDistance(const float slice,
                                              const FogRange& range)
  {
    return range.start * std::pow(range.end / range.start, slice / static_cast<float>(s_fogSliceCount));
  }

  // The inverse, clamped to the volume
  [[nodiscard]] inline float fogDistanceSlice(const float distance,
                                              const FogRange& range)
  {
    const float slice = static_cast<float>(s_fogSliceCount) * std::log(std::max(distance, range.start) / range.start)
      / std::log(range.end / range.start);

    return std::min(slice, static_cast<float>(s_fogSliceCount));
  }

  // Texel k of the integrated volume holds the path to the far side of slice k, at slice coordinate k + 1. The depth
  // texture coordinate of a slice coordinate, which before the first texel is the first texel's
  [[nodiscard]] inline float fogSampleCoordinate(const float slice)
  {
    return (std::max(slice, 1.0f) - 0.5f) / static_cast<float>(s_fogSliceCount);
  }

  [[nodiscard]] inline float fogHeightDensity(const float density,
                                              const float heightFalloff,
                                              const float baseHeight,
                                              const float y)
  {
    return density * std::exp(-heightFalloff * std::max(y - baseHeight, 0.0f));
  }

  // cosTheta is between the view ray and the direction to the light: 1 looks at the light
  [[nodiscard]] inline float henyeyGreenstein(const float cosTheta,
                                              const float g)
  {
    const float base = 1.0f + g * g - 2.0f * g * cosTheta;

    return (1.0f - g * g) / (4.0f * 3.14159265f * base * std::sqrt(base));
  }

  // One step of a path, front to back: scattering is the light scattered toward the eye per unit length, integrated
  // analytically over the step against its own extinction (Hillaire 2015)
  [[nodiscard]] inline FogPath integrateFogStep(const FogPath& path,
                                                const glm::vec3& scattering,
                                                const float extinction,
                                                const float length)
  {
    const float opticalDepth = extinction * length;
    const float passed = std::exp(-opticalDepth);
    const float weight = opticalDepth < s_fogThinStep ? length : (1.0f - passed) / extinction;

    return { path.inScatter + scattering * (weight * path.transmittance), path.transmittance * passed };
  }

} // namespace vke

#endif //VKE_FOG_H
