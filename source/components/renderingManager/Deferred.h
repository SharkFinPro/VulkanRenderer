#ifndef VKE_DEFERRED_H
#define VKE_DEFERRED_H

#include <glm/mat4x4.hpp>
#include <glm/matrix.hpp>
#include <glm/vec4.hpp>
#include <cstdint>

namespace vke {

  // The push block of lighting/DeferredLighting.frag, which shaders/common/DeferredPosition.glsl reads to find the world
  // position of a G-buffer pixel from its depth
  struct DeferredLightingPush {
    // From (ndc x * d, ndc y * d, d, 1), with d the view depth, to the world
    glm::mat4 toWorld { 1.0f };
    // The projection's [2][2] and [3][2], which turn a depth value into a view depth, then 2 / width and 2 / height
    glm::vec4 depthAndScale { 0.0f };
  };

  // For the projection that rasterized the G-buffer (the jittered one of the view's frame), its view matrix and its
  // extent. A perspective projection (w = -z) is assumed. The matrix is composed in double precision, and the depth
  // terms are taken as the floats the vertex shaders used, since the depth values encode with those.
  [[nodiscard]] inline DeferredLightingPush makeDeferredLightingPush(const glm::mat4& projection,
                                                                     const glm::mat4& view,
                                                                     const uint32_t width,
                                                                     const uint32_t height)
  {
    const glm::dmat4 p(projection);

    // To view space: x = (ndc x * d + [2][0] * d) / [0][0], y likewise, z = -d
    glm::dmat4 toView(0.0);
    toView[0][0] = 1.0 / p[0][0];
    toView[1][1] = 1.0 / p[1][1];
    toView[2] = glm::dvec4(p[2][0] / p[0][0], p[2][1] / p[1][1], -1.0, 0.0);
    toView[3][3] = 1.0;

    return {
      .toWorld = glm::mat4(glm::inverse(glm::dmat4(view)) * toView),
      .depthAndScale = { projection[2][2], projection[3][2], 2.0f / static_cast<float>(width),
                         2.0f / static_cast<float>(height) }
    };
  }

} // namespace vke

#endif //VKE_DEFERRED_H
