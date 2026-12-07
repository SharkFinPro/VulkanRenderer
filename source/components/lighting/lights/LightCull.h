#ifndef VKE_LIGHTCULL_H
#define VKE_LIGHTCULL_H

#include <algorithm>
#include <array>
#include <limits>

namespace vke {

  // A light's cull entry: its position and squared range, as the lit shaders read them from the light metadata uniform
  struct LightCullEntry
  {
    std::array<float, 3> position {};
    float rangeSquared = 0.0f;
  };

  // The squared range of a light's cull entry. A light with no range (0) reaches everywhere, so it gets the largest
  // value. Must match the w component the shaders compare against (outOfRange in shaders/common/SceneLighting.glsl).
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

  // Must match outOfRange in shaders/common/SceneLighting.glsl: true when lightAttenuation (LightRange.h) is 0 for a
  // fragment at this position.
  [[nodiscard]] inline bool outOfRange(const LightCullEntry& light,
                                       const std::array<float, 3>& fragPos)
  {
    return distanceSquared(light.position, fragPos) >= light.rangeSquared;
  }

  // The slack nearBox allows on the squared range, so rounding or fused arithmetic can never make it reject a light
  // outOfRange keeps. Must match the factor in nearBox in shaders/common/SceneLighting.glsl.
  inline constexpr float nearBoxMargin = 1.00001f;

  // Must match nearBox in shaders/common/SceneLighting.glsl: true when the light could reach a point of the box, by
  // the squared distance from the light to the nearest point of the box. Conservative: if outOfRange is false for a
  // fragment inside the box, this is true.
  [[nodiscard]] inline bool nearBox(const LightCullEntry& light,
                                    const std::array<float, 3>& boxMin,
                                    const std::array<float, 3>& boxMax)
  {
    float sum = 0.0f;

    for (size_t i = 0; i < 3; ++i)
    {
      const float d = std::max(std::max(boxMin[i] - light.position[i], light.position[i] - boxMax[i]), 0.0f);
      sum += d * d;
    }

    return sum < light.rangeSquared * nearBoxMargin;
  }

} // namespace vke

#endif //VKE_LIGHTCULL_H
