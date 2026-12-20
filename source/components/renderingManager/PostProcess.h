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

  // Every value finite, minEv <= maxEv, speeds not negative, enums in range
  [[nodiscard]] inline bool isValidPostProcessSettings(const PostProcessSettings& settings)
  {
    const ExposureSettings& e = settings.exposure;

    const bool finite = std::isfinite(e.exposureEv) && std::isfinite(e.minEv) && std::isfinite(e.maxEv)
      && std::isfinite(e.brightenSpeed) && std::isfinite(e.darkenSpeed);

    return finite && e.minEv <= e.maxEv && e.brightenSpeed >= 0.0f && e.darkenSpeed >= 0.0f
      && settings.tonemap <= TonemapOperator::khronosPbrNeutral && e.mode <= ExposureMode::automatic;
  }

} // namespace vke

#endif //VKE_POSTPROCESS_H
