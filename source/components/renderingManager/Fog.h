#ifndef VKE_FOG_H
#define VKE_FOG_H

#include "PostProcess.h"
#include "Sky.h"
#include "utilities/LightingSpace.h"
#include <glm/common.hpp>
#include <glm/geometric.hpp>
#include <glm/mat4x4.hpp>
#include <glm/vec3.hpp>
#include <glm/vec4.hpp>
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>

// The math of the volumetric fog (shaders/post/Fog.glsl mirrors it), free of Vulkan so the fog headless test compiles
// it alone. The froxel volume is a grid of pixel tile columns and depth slices, sized by FogDetail (fogGrid), with the
// slices spaced exponentially in distance from the eye between the near plane and the fog's far end.
namespace vke {

  inline constexpr uint32_t s_fogTileSize = 16;
  inline constexpr uint32_t s_fogSliceCount = 64;
  inline constexpr uint32_t s_fogLowTileSize = 2 * s_fogTileSize;
  inline constexpr uint32_t s_fogLowSliceCount = s_fogSliceCount / 2;
  inline constexpr uint32_t s_fogGroupSize = 8;

  // Below this optical depth a step takes its first order form
  inline constexpr float s_fogThinStep = 1e-4f;

  // The dither of the lookup into the volume, in slices
  inline constexpr float s_fogDitherSlices = 0.5f;

  // The directions the sky's ambient is averaged over
  inline constexpr int s_fogSkySamples = 16;

  // The uniform block of the fog shaders
  struct FogUniform {
    glm::mat4 inverseProjection; // Unjittered; NDC to view space
    glm::mat4 inverseView;
    glm::vec4 albedoAnisotropy;  // Albedo, Henyey-Greenstein g
    glm::vec4 medium;            // Density, height falloff, base height, 0
    glm::vec4 range;             // Near and far end of the volume, dither frame, slice count
    // xyz the mean of the sky's gradient times the ambient intensity; w 1 when the view's directional shadows are
    // on, else 0, which only the traced inject pass reads
    glm::vec4 ambient;
  };

  static_assert(sizeof(FogUniform) == 192 && offsetof(FogUniform, albedoAnisotropy) == 128
                && offsetof(FogUniform, medium) == 144 && offsetof(FogUniform, range) == 160
                && offsetof(FogUniform, ambient) == 176);

  struct FogGrid {
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t slices = s_fogSliceCount;

    [[nodiscard]] bool operator==(const FogGrid&) const = default;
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

  // The mean of the sky's gradient over the sphere, which an isotropic phase function scatters into every direction.
  // Without the disc and the stars: the disc stands for a light, which the fog scatters by itself.
  [[nodiscard]] inline glm::vec3 fogSkyAmbient(const SkySettings& sky,
                                               const LightingSpace space)
  {
    constexpr float goldenAngle = 2.39996323f;
    glm::vec3 sum { 0.0f };

    for (int i = 0; i < s_fogSkySamples; ++i)
    {
      const float y = 1.0f - (2.0f * static_cast<float>(i) + 1.0f) / static_cast<float>(s_fogSkySamples);
      const float radius = std::sqrt(1.0f - y * y);
      const float angle = goldenAngle * static_cast<float>(i);

      const glm::vec3 direction(std::cos(angle) * radius, y, std::sin(angle) * radius);

      sum += sceneColorPastWhite(skyGradient(sky, direction), space);
    }

    return sum / static_cast<float>(s_fogSkySamples);
  }

  [[nodiscard]] constexpr FogGrid fogGrid(const uint32_t width,
                                          const uint32_t height,
                                          const FogDetail detail = FogDetail::full)
  {
    const bool low = detail == FogDetail::low;
    const uint32_t tile = low ? s_fogLowTileSize : s_fogTileSize;

    return { (width + tile - 1) / tile, (height + tile - 1) / tile, low ? s_fogLowSliceCount : s_fogSliceCount };
  }

  // From the near plane to maxDistance, cut at the far plane, and never empty
  [[nodiscard]] constexpr FogRange fogRange(const float nearPlane,
                                            const float farPlane,
                                            const float maxDistance)
  {
    return { nearPlane, std::max(std::min(maxDistance, farPlane), nearPlane * 2.0f) };
  }

  // The distance at a slice coordinate, 0 (the start) to the grid's slice count (the end)
  [[nodiscard]] inline float fogSliceDistance(const float slice,
                                              const FogRange& range,
                                              const uint32_t slices = s_fogSliceCount)
  {
    return range.start * std::pow(range.end / range.start, slice / static_cast<float>(slices));
  }

  // The inverse, clamped to the volume
  [[nodiscard]] inline float fogDistanceSlice(const float distance,
                                              const FogRange& range,
                                              const uint32_t slices = s_fogSliceCount)
  {
    const float slice = static_cast<float>(slices) * std::log(std::max(distance, range.start) / range.start)
      / std::log(range.end / range.start);

    return std::min(slice, static_cast<float>(slices));
  }

  // Texel k of the integrated volume holds the path to the far side of slice k, at slice coordinate k + 1. The depth
  // texture coordinate of a slice coordinate, which before the first texel is the first texel's
  [[nodiscard]] inline float fogSampleCoordinate(const float slice,
                                                 const uint32_t slices = s_fogSliceCount)
  {
    return (std::max(slice, 1.0f) - 0.5f) / static_cast<float>(slices);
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

  // What a draw that blends over the fogged scene shows, over the path to its own fragment (FogSample.glsl). Alpha
  // blended, it brings the in-scatter of its distance with it.
  [[nodiscard]] inline glm::vec3 fogBlendedColor(const glm::vec3& color,
                                                 const FogPath& path)
  {
    return color * path.transmittance + path.inScatter;
  }

  // Added, it brings none: what it adds to holds the in-scatter already
  [[nodiscard]] inline glm::vec3 fogAddedColor(const glm::vec3& color,
                                               const FogPath& path)
  {
    return color * path.transmittance;
  }

} // namespace vke

#endif //VKE_FOG_H
