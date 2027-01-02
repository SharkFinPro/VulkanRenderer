#ifndef VKE_RIGVISIBILITY_H
#define VKE_RIGVISIBILITY_H

#include "components/lighting/lights/ShadowBias.h"
#include "utilities/Bounds.h"
#include "utilities/Frustum.h"
#include <glm/geometric.hpp>
#include <glm/mat4x4.hpp>
#include <glm/vec3.hpp>
#include <glm/vec4.hpp>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <limits>
#include <vector>

namespace vke {

  // The most texels that a shadow lookup can be from the point it is for: moved by the bias, spread by the filter and
  // slid along the light with both (ShadowBias.h, ShadowFilter.h), then blended between neighboring texels
  [[nodiscard]] inline float shadowLookupReach(const ShadowBias& bias,
                                               const float filterRadius)
  {
    const float slide = s_maxShadowBiasTangent;

    return bias.normalOffset + bias.constant + bias.slope * slide + filterRadius * std::sqrt(1.0f + slide * slide) +
           2.0f;
  }

  // Of a rig, in world space: the pose it took, and the one its vertices hold, which is what shadow maps and the TLAS
  // have of it while it waits to be skinned
  [[nodiscard]] inline AABB rigBounds(const AABB& pose,
                                      const AABB& vertices,
                                      const glm::mat4& model)
  {
    return transformAABB({ .min = glm::min(pose.min, vertices.min), .max = glm::max(pose.max, vertices.max) }, model);
  }

  struct RigScene {
    // A pipeline draws a rig outside its bounds
    bool displacesRigs = false;
    bool rayTraced = false;
    // Any traced object reflects or refracts, which sends rays anywhere
    bool bendsRays = false;
    // Their palettes may hold mirrors
    bool volumeSurfaces = false;
  };

  // Whether the frame may show a rig wherever it is
  [[nodiscard]] constexpr bool showsRigsAnywhere(const RigScene& scene)
  {
    return scene.displacesRigs || (scene.rayTraced && (scene.bendsRays || scene.volumeSurfaces));
  }

  // Tells the rigs that a frame can show, themselves or their shadows, from those that it cannot. It never takes one
  // that shows for one that does not, but may do the opposite, as it does whenever a number is not finite. Every view
  // counts for every rig and light, whatever their view masks. Engine-independent, checked by the headless
  // test rigVisibility.
  class RigVisibility {
  public:
    // A box is taken this much larger on each side, in parts of its diagonal. A rig that walks into view was therefore
    // skinned in the frame before, mostly, and its vertices know how far they moved.
    static constexpr float s_margin = 0.5f;

    // With more that reach the views, asking about each would cost more than it saves, and every rig counts as shown
    static constexpr size_t s_maxLights = 64;

    void clear()
    {
      m_views.clear();
      m_lights.clear();
      m_showsAll = false;
    }

    // For what can show a rig from anywhere, as reflections do
    void showAll()
    {
      m_showsAll = true;
    }

    // Of the planes only the sides count: fog can sample shadows a little before the near plane and past the far one
    void addView(const Frustum& frustum)
    {
      const std::array<glm::vec4, 6>& planes = frustum.getPlanes();
      m_views.push_back({ planes[0], planes[1], planes[2], planes[3] });
    }

    // A view whose shadow rays start off what it sees, by at most lift for each unit of depth. nearPlane is how far its
    // near plane is from the camera.
    void addLiftedView(const Frustum& frustum,
                       const float nearPlane,
                       const float lift)
    {
      addView(frustum);

      // The start may be nearer than what is seen, by the lift too
      const float slope = lift < 1.0f ? lift / (1.0f - lift) : std::numeric_limits<float>::infinity();
      const glm::vec4 depth = frustum.getPlanes()[4] + glm::vec4(0.0f, 0.0f, 0.0f, nearPlane);

      for (glm::vec4& plane : m_views.back())
      {
        plane += slope * depth;
        plane /= glm::length(glm::vec3(plane));
      }
    }

    // direction is the way it shines, and lookup how far a shadow lookup can be from its point in world units
    void addDirectionalLight(const glm::vec3 direction,
                             const float lookup)
    {
      addLight({ .at = direction, .lookup = lookup, .directional = true });
    }

    // After the views. It shines as far as range, or without an end at 0. lookup is how far a shadow lookup can be from
    // its point, for each unit from the light to there.
    void addPositionalLight(const glm::vec3 position,
                            const float range,
                            const float lookup)
    {
      // From the point to the lookup it is at most so much of the way from the light to the lookup
      const float spread = lookup < 1.0f ? lookup / (1.0f - lookup) : std::numeric_limits<float>::infinity();
      const Light light { .at = position, .range = range * (1.0f + lookup), .lookup = spread };

      if (std::ranges::any_of(m_views, [&light](const View& view) { return reaches(light, view); }))
      {
        addLight(light);
      }
    }

    // Whether anything in the world box, or its shadow, can be in any view
    [[nodiscard]] bool shows(const AABB& box) const
    {
      if (m_showsAll || box.isEmpty())
      {
        return true;
      }

      const glm::vec3 margin(s_margin * glm::length(box.max - box.min));
      const AABB grown { .min = box.min - margin, .max = box.max + margin };

      return std::ranges::any_of(m_views, [&grown](const View& view) { return !isOutside(view, grown); }) ||
             std::ranges::any_of(m_lights, [this, &grown](const Light& light) { return showsShadow(light, grown); });
    }

  private:
    // Planes whose normals point inside
    using View = std::array<glm::vec4, 4>;

    struct Light {
      // The position, or the way a directional light shines
      glm::vec3 at { 0.0f };
      float range = 0.0f;
      float lookup = 0.0f;
      bool directional = false;
    };

    std::vector<View> m_views;
    std::vector<Light> m_lights;
    bool m_showsAll = false;

    void addLight(const Light& light)
    {
      m_lights.push_back(light);
      m_showsAll = m_showsAll || m_lights.size() > s_maxLights;
    }

    // How far the box reaches along the direction
    [[nodiscard]] static float extentAlong(const AABB& box,
                                           const glm::vec3 direction)
    {
      return glm::dot(direction, box.center()) + glm::dot(glm::abs(direction), box.halfExtents());
    }

    [[nodiscard]] static bool isOutside(const View& view,
                                        const AABB& box)
    {
      return std::ranges::any_of(view, [&box](const glm::vec4& plane) {
        return extentAlong(box, glm::vec3(plane)) + plane.w < 0.0f;
      });
    }

    [[nodiscard]] static bool reaches(const Light& light,
                                      const View& view)
    {
      return light.range == 0.0f || std::ranges::none_of(view, [&light](const glm::vec4& plane) {
        return glm::dot(glm::vec3(plane), light.at) + plane.w < -light.range;
      });
    }

    [[nodiscard]] bool showsShadow(const Light& light,
                                   const AABB& box) const
    {
      if (light.directional)
      {
        return std::ranges::any_of(m_views, [&light, &box](const View& view) {
          return std::ranges::none_of(view, [&light, &box](const glm::vec4& plane) {
            const glm::vec3 normal(plane);

            // Outside, and further outside the longer the shadow
            return extentAlong(box, normal) + plane.w + light.lookup < 0.0f && glm::dot(normal, light.at) <= 0.0f;
          });
        });
      }

      if (light.range != 0.0f && !intersectsSphere(box, light.at, light.range))
      {
        return false;
      }

      // The shadow of a point is on the ray from the light through it, from there on, and is as wide as it is far
      const float spread = light.lookup * (glm::length(box.center() - light.at) + glm::length(box.halfExtents()));

      return std::ranges::any_of(m_views, [&light, &box, spread](const View& view) {
        return std::ranges::none_of(view, [&light, &box, spread](const glm::vec4& plane) {
          const glm::vec3 normal(plane);
          const float inward = extentAlong(box, normal) - glm::dot(normal, light.at) + spread;

          return inward <= 0.0f && glm::dot(normal, light.at) + plane.w + inward < 0.0f;
        });
      });
    }
  };

} // namespace vke

#endif //VKE_RIGVISIBILITY_H
