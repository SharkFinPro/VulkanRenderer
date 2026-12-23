#ifndef VKE_LIGHTSELECTION_H
#define VKE_LIGHTSELECTION_H

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>

namespace vke {

  // The light buffers hold this many lights of a type; later submissions are ignored
  inline constexpr size_t s_maxLightsPerType = 64;

  // The shadow map bindings hold this many maps of a type
  inline constexpr size_t s_maxShadowMapsPerType = 16;

  // Which of a type's submitted lights get a shadow map. Only the first count entries of lightOf are used.
  struct ShadowMapAssignment {
    // The map of each light in the light buffer, or -1 when it has none
    std::array<int32_t, s_maxLightsPerType> mapOf = [] {
      std::array<int32_t, s_maxLightsPerType> none {};
      none.fill(-1);
      return none;
    }();
    // The submitted light each map belongs to
    std::array<uint32_t, s_maxShadowMapsPerType> lightOf {};
    uint32_t count = 0;
  };

  // The first casters among the lights in the light buffer get the maps, in submission order. castsShadows(i) says
  // whether submitted light i casts shadows; it is only asked about lights in the buffer.
  template <typename CastsShadows>
  [[nodiscard]] ShadowMapAssignment assignShadowMaps(const size_t submittedLights,
                                                     CastsShadows&& castsShadows)
  {
    ShadowMapAssignment assignment;

    const size_t buffered = std::min(submittedLights, s_maxLightsPerType);

    for (size_t i = 0; i < buffered && assignment.count < s_maxShadowMapsPerType; ++i)
    {
      if (castsShadows(i))
      {
        assignment.mapOf[i] = static_cast<int32_t>(assignment.count);
        assignment.lightOf[assignment.count++] = static_cast<uint32_t>(i);
      }
    }

    return assignment;
  }

} // namespace vke

#endif //VKE_LIGHTSELECTION_H
