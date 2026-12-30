#ifndef VKE_SHADOWQUALITY_H
#define VKE_SHADOWQUALITY_H

#include "LightRange.h"
#include "utilities/Bounds.h"
#include <glm/common.hpp>
#include <glm/geometric.hpp>
#include <glm/vec3.hpp>
#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdint>

namespace vke {

  // How fine the shadow maps are and how they are read (LightingManager::setShadowQuality). Sizes are the side of a map
  // in texels: powers of two from s_minShadowMapSize to s_maxShadowMapSize, within what the device's images allow. Ray
  // traced shadows use no maps, so only the fog's shadows follow these in a ray traced view.
  struct ShadowQuality {
    uint32_t pointMapSize = 1024;
    uint32_t spotMapSize = 1024;
    uint32_t directionalMapSize = 2048;
    // The layers of a directional light's map, 1 to 4, and the most cascades any directional light is fitted
    uint32_t maxCascades = 4;
    // Comparison lookups of a filtered shadow: 1, 4 or 16
    uint32_t filterSamples = 16;
    // A render object whose bounds cover fewer than this many texels of a shadow map face or cascade is not drawn into
    // it; 0 to 64, where 0 draws them all
    float minCasterTexels = 0.0f;
  };

  inline constexpr uint32_t s_minShadowMapSize = 128;
  inline constexpr uint32_t s_maxShadowMapSize = 8192;
  inline constexpr float s_maxMinCasterTexels = 64.0f;

  [[nodiscard]] constexpr bool isValidShadowMapSize(const uint32_t size,
                                                    const uint32_t deviceMax)
  {
    return std::has_single_bit(size) && size >= s_minShadowMapSize && size <= std::min(s_maxShadowMapSize, deviceMax);
  }

  // maxImageDimension2D bounds the spot and directional maps, maxImageDimensionCube the point lights' cube faces
  [[nodiscard]] inline bool isValidShadowQuality(const ShadowQuality& quality,
                                                 const uint32_t maxImageDimension2D,
                                                 const uint32_t maxImageDimensionCube)
  {
    const bool sizes = isValidShadowMapSize(quality.pointMapSize, maxImageDimensionCube) &&
                       isValidShadowMapSize(quality.spotMapSize, maxImageDimension2D) &&
                       isValidShadowMapSize(quality.directionalMapSize, maxImageDimension2D);
    const bool samples = quality.filterSamples == 1 || quality.filterSamples == 4 || quality.filterSamples == 16;

    return sizes && samples && quality.maxCascades >= 1 && quality.maxCascades <= 4 &&
           std::isfinite(quality.minCasterTexels) && quality.minCasterTexels >= 0.0f &&
           quality.minCasterTexels <= s_maxMinCasterTexels;
  }

  // A light's filter radius as the shaders take it: 0, a single lookup without the disc, with 1 filter sample. Chosen
  // here: a shader test when picking the radius cost about 23% of deferred lighting (the one after the rim taps, none).
  [[nodiscard]] inline float sampledShadowFilterRadius(const float radius,
                                                       const uint32_t filterSamples)
  {
    return filterSamples > 1 ? radius : 0.0f;
  }

  // Whether a box is smaller, by its diagonal, than minTexels texels that are texelSize wide in the world. False for
  // minTexels 0 and for an empty box.
  [[nodiscard]] inline bool isSmallShadowCaster(const AABB& bounds,
                                                const float texelSize,
                                                const float minTexels)
  {
    if (!(minTexels > 0.0f) || bounds.isEmpty())
    {
      return false;
    }

    const glm::vec3 diagonal = bounds.max - bounds.min;
    const float limit = minTexels * texelSize;

    return glm::dot(diagonal, diagonal) < limit * limit;
  }

  // The same for a perspective map (a point light's face, a spot light's), whose texels are texelPerDepth wide per unit
  // of distance from the light: taken at the box's nearest point, so a caster around or beside the light is never small
  [[nodiscard]] inline bool isSmallShadowCaster(const AABB& bounds,
                                                const glm::vec3& lightPosition,
                                                const float texelPerDepth,
                                                const float minTexels)
  {
    if (!(minTexels > 0.0f) || bounds.isEmpty())
    {
      return false;
    }

    const float distance = glm::length(glm::clamp(lightPosition, bounds.min, bounds.max) - lightPosition);

    return isSmallShadowCaster(bounds, texelPerDepth * std::max(distance, s_lightShadowNearPlane), minTexels);
  }

} // namespace vke

#endif //VKE_SHADOWQUALITY_H
