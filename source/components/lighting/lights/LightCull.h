#ifndef VKE_LIGHTCULL_H
#define VKE_LIGHTCULL_H

#include <limits>

namespace vke {

  // The squared range of a light's cull entry (LightMetadataUniform), which the hit shader compares a squared distance
  // with (reachesCull in shaders/rayTracing/HitLights.glsl). A light with no range (0) reaches everywhere, so it gets
  // the largest value.
  [[nodiscard]] inline float cullRangeSquared(const float range)
  {
    return range > 0.0f ? range * range : std::numeric_limits<float>::max();
  }

} // namespace vke

#endif //VKE_LIGHTCULL_H
