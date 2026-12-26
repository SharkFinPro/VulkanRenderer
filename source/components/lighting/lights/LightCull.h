#ifndef VKE_LIGHTCULL_H
#define VKE_LIGHTCULL_H

#include <algorithm>
#include <array>
#include <limits>

namespace vke {

  // A light's cull entry: its position and squared range, as the fog and hit shaders read them
  struct LightCullEntry
  {
    std::array<float, 3> position {};
    float rangeSquared = 0.0f;
  };

  // The squared range of a light's cull entry. A light with no range (0) reaches everywhere, so it gets the largest
  // value. Must match the w component the shaders compare against (outOfRange in shaders/post/FogInject.comp).
  [[nodiscard]] inline float cullRangeSquared(const float range)
  {
    return range > 0.0f ? range * range : std::numeric_limits<float>::max();
  }

  [[nodiscard]] inline float distanceSquared(const std::array<float, 3>& a,
                                             const std::array<float, 3>& b)
  {
    float sum = 0.0f;

    for (size_t i = 0; i < 3; ++i)
    {
      const float d = a[i] - b[i];
      sum += d * d;
    }

    return sum;
  }

  // Must match outOfRange in shaders/post/FogInject.comp: true when lightAttenuation (LightRange.h) is 0 for a
  // fragment at this position.
  [[nodiscard]] inline bool outOfRange(const LightCullEntry& light,
                                       const std::array<float, 3>& fragPos)
  {
    return distanceSquared(light.position, fragPos) >= light.rangeSquared;
  }

} // namespace vke

#endif //VKE_LIGHTCULL_H
