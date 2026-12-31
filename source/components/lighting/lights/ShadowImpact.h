#ifndef VKE_SHADOWIMPACT_H
#define VKE_SHADOWIMPACT_H

#include "components/renderingManager/ViewMask.h"
#include "utilities/Frustum.h"
#include <glm/geometric.hpp>
#include <glm/vec3.hpp>
#include <glm/vec4.hpp>
#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>
#include <span>

namespace vke {

  // A rendered view's camera, as the shadow maps are chosen for it
  struct CameraView {
    glm::vec3 position {};
    Frustum frustum;
    ViewMask viewMask {}; // The view's own (View::getViewMask)
  };

  // Whether a light with this mask lights any of the views
  [[nodiscard]] inline bool isLitView(const std::span<const CameraView> views,
                                      const ViewMask lightMask)
  {
    return std::ranges::any_of(views, [lightMask](const CameraView& view) { return lightMask.includes(view.viewMask); });
  }

  // A sphere that holds everywhere a light's shadows can appear
  struct ShadowVolume {
    glm::vec3 center {};
    float radius = 0.0f;
  };

  // The smallest sphere around a spot light's cone. shadowRange is how far along the axis its map reaches and
  // lightRange how far from the light it shines (0 for no limit). The cone ends at the range, or else flat at the
  // shadow range, where its rim is farther from the light than the shadow range. direction is unit length and
  // halfAngle, in radians, below a right angle.
  [[nodiscard]] inline ShadowVolume spotShadowVolume(const glm::vec3 position,
                                                     const glm::vec3 direction,
                                                     const float shadowRange,
                                                     const float lightRange,
                                                     const float halfAngle)
  {
    // Keeps the center and radius of a huge range finite
    constexpr float longest = 1e30f;
    const float cosine = std::cos(halfAngle);
    const float slant = std::min({ shadowRange / cosine, lightRange > 0.0f ? lightRange : longest, longest });

    // Up to 45 degrees the sphere through the apex and the rim; past it, the sphere the rim is a great circle of
    if (cosine >= std::numbers::sqrt2_v<float> * 0.5f)
    {
      const float radius = slant / (2.0f * cosine);

      return { position + direction * radius, radius };
    }

    return { position + direction * (slant * cosine), slant * std::sin(halfAngle) };
  }

  // In [0, 1]: 1 with the center inside the frustum, falling to 0 as it gets a radius outside a plane, where
  // Frustum::intersects rejects the sphere
  [[nodiscard]] inline float viewVisibility(const Frustum& frustum,
                                            const ShadowVolume& volume)
  {
    float outside = 0.0f;

    for (const glm::vec4& plane : frustum.getPlanes())
    {
      outside = std::max(outside, -(glm::dot(glm::vec3(plane), volume.center) + plane.w));
    }

    if (!(outside < volume.radius))
    {
      return 0.0f;
    }

    const float ratio = outside / volume.radius;
    const float left = 1.0f - ratio * ratio;

    return left * left;
  }

  // A directional light reaches everything the views see, so its impact is its brightness. Always finite and not
  // negative; a NaN gives 0.
  [[nodiscard]] inline float directionalShadowImpact(const float brightness)
  {
    return brightness > 0.0f ? std::min(brightness, std::numeric_limits<float>::max()) : 0.0f;
  }

  // How much a point or spot light's shadows matter to the views it lights, the most to any of them; 0 when none can
  // see them. A
  // light with a range counts by its falloff summed over the range; one without (range 0) lights the whole picture, and
  // its nearness only separates equal lights. Always finite and not negative; a NaN gives 0.
  [[nodiscard]] inline float shadowImpact(const float brightness,
                                          const float range,
                                          const ShadowVolume& volume,
                                          const glm::vec3 lightPosition,
                                          const std::span<const CameraView> views,
                                          const ViewMask lightMask = {})
  {
    const double reach = range;
    double best = 0.0;

    for (const CameraView& view : views)
    {
      if (!lightMask.includes(view.viewMask))
      {
        continue;
      }

      const glm::dvec3 offset = glm::dvec3(view.position) - glm::dvec3(lightPosition);
      const double nearness = 1.0 / (1.0 + glm::dot(offset, offset));
      const double covered = range > 0.0f ? std::log1p(reach * reach) * nearness : 1.0 + nearness;
      const double impact = viewVisibility(view.frustum, volume) * static_cast<double>(brightness) * covered;

      // A NaN is never greater
      best = impact > best ? impact : best;
    }

    return static_cast<float>(std::min(best, static_cast<double>(std::numeric_limits<float>::max())));
  }

} // namespace vke

#endif //VKE_SHADOWIMPACT_H
