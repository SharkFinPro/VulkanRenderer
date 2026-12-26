#ifndef VKE_SHADOWMAPLIMITS_H
#define VKE_SHADOWMAPLIMITS_H

#include "LightSelection.h"
#include "utilities/TextureSlots.h"
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <vector>

namespace vke {

  // The most shadow maps of each light type that may exist, which bounds the memory they take: 24 MiB per point light,
  // 4 MiB per spot light and 64 MiB per directional light. Maps are made only for lights that cast shadows, so a limit
  // is a ceiling and not a cost. When more lights cast shadows, those whose shadows matter most to the views get the
  // maps (ShadowImpact.h); with 0 a type has no shadows. Ray traced shadows need no maps, so the limits do not apply to
  // them. The defaults (704 MiB) can be raised to what the device can bind (GpuCapabilities::maxShadowMaps). A map in
  // use belongs to a lit light, so no more are in use than the lights a frame holds (LightSelection.h).
  struct ShadowMapLimits {
    uint32_t pointLights = 16;
    uint32_t spotLights = 16;
    uint32_t directionalLights = 4;
  };

  [[nodiscard]] constexpr uint32_t countOf(const ShadowMapLimits& limits)
  {
    return limits.pointLights + limits.spotLights + limits.directionalLights;
  }

  // The most any device is taken to bind
  inline constexpr ShadowMapLimits s_shadowMapCeiling { 256, 256, 64 };

  // Descriptors kept for the other bindings of the stages that read the maps, and of a pipeline layout with the
  // lighting set (the ray tracing volume palettes among them)
  inline constexpr uint32_t s_shadowMapSamplerReserve = 512;

  // The most maps of each type a device with these limits can bind, never below the defaults, which every device is
  // given. The maps get half of what the reserve leaves of the smallest limit, the other half being the ray tracing
  // texture array's (rayTracingTextureCapacity). Short of the ceilings, each type gets its default and the same part of
  // the way from there to its ceiling.
  [[nodiscard]] constexpr ShadowMapLimits maxShadowMapLimits(const SamplerLimits& limits)
  {
    constexpr ShadowMapLimits byDefault;
    constexpr uint32_t defaultMaps = countOf(byDefault);
    constexpr uint32_t ceilingMaps = countOf(s_shadowMapCeiling);

    const uint32_t smallest = std::min({ limits.perStageSamplers, limits.perStageSampledImages, limits.perSetSamplers,
                                         limits.perSetSampledImages, limits.perStageResources });
    const uint32_t budget = smallest > s_shadowMapSamplerReserve ? (smallest - s_shadowMapSamplerReserve) / 2 : 0;
    const uint32_t extra = std::clamp(budget, defaultMaps, ceilingMaps) - defaultMaps;

    const auto share = [extra](const uint32_t atLeast, const uint32_t atMost) {
      return atLeast + extra * (atMost - atLeast) / (ceilingMaps - defaultMaps);
    };

    return {
      .pointLights = share(byDefault.pointLights, s_shadowMapCeiling.pointLights),
      .spotLights = share(byDefault.spotLights, s_shadowMapCeiling.spotLights),
      .directionalLights = share(byDefault.directionalLights, s_shadowMapCeiling.directionalLights)
    };
  }

  [[nodiscard]] constexpr bool isValidShadowMapLimits(const ShadowMapLimits& limits,
                                                      const ShadowMapLimits& maximum)
  {
    return limits.pointLights <= maximum.pointLights && limits.spotLights <= maximum.spotLights &&
           limits.directionalLights <= maximum.directionalLights;
  }

  // Frames a shadow map stays unused before it is freed, so that shadows switched off and on again reuse it
  inline constexpr uint32_t s_shadowMapIdleFrames = 120;

  // How many maps of a type to hold. A frame uses the first maps, so the last ones are idle the longest.
  class ShadowMapUsage {
  public:
    // Counts a frame that uses count maps and could use up to wanted, if the views turned to every light. Returns how
    // many to hold: at least count, growing by one a frame up to wanted, so that turning the camera to many lights does
    // not make many maps at once. Only the maps past both are idle. Neither goes past getMost().
    size_t use(size_t count,
               size_t wanted)
    {
      count = std::min(count, m_most);
      wanted = std::min(wanted, m_most);
      const size_t busy = std::max(count, wanted);

      // Grows with the most maps ever asked for, so that a warm frame allocates nothing
      if (busy > m_idleFrames.size())
      {
        m_idleFrames.resize(busy);
      }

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

    // Holds no more than this many from now on, and forgets any failure; returns how many to hold. The maps it lets go,
    // of this type or another, may keep their memory for some frames, so a failure in the next freeingFrames is tried
    // again the frame after.
    size_t limit(const size_t most,
                 const uint32_t freeingFrames)
    {
      m_held = std::min(m_held, most);
      m_most = s_noFailure;
      m_freeingFrames = freeingFrames;

      return m_held;
    }

    // Once per frame, before getMost() is asked for
    void startFrame()
    {
      if (m_freeingFrames > 0)
      {
        --m_freeingFrames;
        m_most = s_noFailure;
      }
    }

    // There is no memory for more than the maps made. Returns whether that stands until limit(), and is not tried again.
    [[nodiscard]] bool fail(const size_t made)
    {
      m_most = made;
      m_held = std::min(m_held, made);

      return m_freeingFrames == 0;
    }

    // The most maps there is memory for, as far as is known
    [[nodiscard]] size_t getMost() const
    {
      return m_most;
    }

  private:
    static constexpr size_t s_noFailure = std::numeric_limits<size_t>::max();

    std::vector<uint32_t> m_idleFrames;
    size_t m_held = 0;
    size_t m_most = s_noFailure;
    uint32_t m_freeingFrames = 0;
  };

} // namespace vke

#endif //VKE_SHADOWMAPLIMITS_H
