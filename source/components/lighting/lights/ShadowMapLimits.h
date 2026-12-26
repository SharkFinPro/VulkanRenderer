#ifndef VKE_SHADOWMAPLIMITS_H
#define VKE_SHADOWMAPLIMITS_H

#include "LightSelection.h"
#include <array>
#include <cstddef>
#include <cstdint>

namespace vke {

  // The most shadow maps of each light type that may exist, which bounds the memory they take: 24 MiB per point light,
  // 4 MiB per spot light and 64 MiB per directional light. Maps are made only for lights that cast shadows, so a limit
  // is a ceiling and not a cost. When more lights cast shadows, those whose shadows matter most to the views get the
  // maps (ShadowImpact.h); with 0 a type has no shadows. Ray traced shadows need no maps, so the limits do not apply to
  // them. The defaults are the most the shaders can read (704 MiB).
  struct ShadowMapLimits {
    uint32_t pointLights = static_cast<uint32_t>(s_maxShadowMapsPerType);
    uint32_t spotLights = static_cast<uint32_t>(s_maxShadowMapsPerType);
    uint32_t directionalLights = static_cast<uint32_t>(s_maxDirectionalLights);
  };

  [[nodiscard]] inline bool isValidShadowMapLimits(const ShadowMapLimits& limits)
  {
    return limits.pointLights <= s_maxShadowMapsPerType && limits.spotLights <= s_maxShadowMapsPerType &&
           limits.directionalLights <= s_maxDirectionalLights;
  }

  // Frames a shadow map stays unused before it is freed, so that shadows switched off and on again reuse it
  inline constexpr uint32_t s_shadowMapIdleFrames = 120;

  // How many maps of a type to hold. A frame uses the first maps, so the last ones are idle the longest.
  class ShadowMapUsage {
  public:
    // Counts a frame that uses count maps and could use up to wanted, both at most s_maxShadowMapsPerType, if the views
    // turned to every light. Returns how many to hold: at least count, growing by one a frame up to wanted, so that
    // turning the camera to many lights does not make many maps at once. Only the maps past both are idle.
    size_t use(const size_t count,
               const size_t wanted)
    {
      const size_t busy = count > wanted ? count : wanted;

      for (size_t map = 0; map < m_idleFrames.size(); ++map)
      {
        m_idleFrames[map] = map < busy ? 0 : m_idleFrames[map] + 1;
      }

      m_held = m_held < wanted ? m_held + 1 : m_held;
      m_held = m_held < count ? count : m_held;

      // One a frame, since freeing the memory takes the driver a while
      if (m_held > busy && m_idleFrames[m_held - 1] > s_shadowMapIdleFrames)
      {
        --m_held;
      }

      return m_held;
    }

    // Holds no more than this many from now on; returns how many to hold
    size_t limit(const size_t most)
    {
      m_held = m_held > most ? most : m_held;

      return m_held;
    }

  private:
    std::array<uint32_t, s_maxShadowMapsPerType> m_idleFrames {};
    size_t m_held = 0;
  };

} // namespace vke

#endif //VKE_SHADOWMAPLIMITS_H
