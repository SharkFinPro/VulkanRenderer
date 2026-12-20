#ifndef VKE_POSTPROCESS_H
#define VKE_POSTPROCESS_H

#include <cmath>
#include <cstdint>

namespace vke {

  // How the HDR scene color is mapped to the display. The values match post/Tonemap.glsl.
  enum class TonemapOperator : uint32_t { clamp, reinhard, acesFitted, khronosPbrNeutral };

  enum class ExposureMode : uint32_t { manual, automatic };

  struct ExposureSettings {
    ExposureMode mode = ExposureMode::manual;
    // Manual: the scene is scaled by 2^exposureEv. Automatic: compensation added to the measured exposure.
    float exposureEv = 0.0f;
    // Automatic: the exposure (the EV of the scale applied) stays within [minEv, maxEv]
    float minEv = -10.0f;
    float maxEv = 10.0f;
    // Automatic: the adaptation rate in 1/s when the scene gets brighter, and when it gets darker
    float brightenSpeed = 3.0f;
    float darkenSpeed = 1.0f;
  };

  // The defaults leave the scene as the 8-bit pipeline showed it: clamped, scaled by exactly 1
  struct PostProcessSettings {
    TonemapOperator tonemap = TonemapOperator::clamp;
    ExposureSettings exposure;
  };

  // The exposure values stay within [-s_maxExposureEv, s_maxExposureEv], far past what a half float scene can show
  inline constexpr float s_maxExposureEv = 64.0f;

  [[nodiscard]] inline bool isValidEv(const float ev)
  {
    return ev >= -s_maxExposureEv && ev <= s_maxExposureEv;
  }

  [[nodiscard]] inline bool isValidExposureSettings(const ExposureSettings& e)
  {
    return isValidEv(e.exposureEv) && isValidEv(e.minEv) && isValidEv(e.maxEv) && e.minEv <= e.maxEv
      && std::isfinite(e.brightenSpeed) && std::isfinite(e.darkenSpeed) && e.brightenSpeed >= 0.0f
      && e.darkenSpeed >= 0.0f && e.mode <= ExposureMode::automatic;
  }

  // The EVs finite and within +-s_maxExposureEv, minEv <= maxEv, speeds finite and not negative, enums in range
  [[nodiscard]] inline bool isValidPostProcessSettings(const PostProcessSettings& settings)
  {
    return settings.tonemap <= TonemapOperator::khronosPbrNeutral && isValidExposureSettings(settings.exposure);
  }

} // namespace vke

#endif //VKE_POSTPROCESS_H
