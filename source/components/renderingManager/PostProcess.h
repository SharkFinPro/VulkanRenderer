#ifndef VKE_POSTPROCESS_H
#define VKE_POSTPROCESS_H

#include <cmath>
#include <cstdint>

namespace vke {

  // How the HDR scene color is mapped to the display. The values match post/Tonemap.glsl.
  enum class TonemapOperator : uint32_t { clamp, reinhard, acesFitted, khronosPbrNeutral };

  enum class ExposureMode : uint32_t { manual, automatic };

  // What a view shows in place of its tonemapped image. A debug view replaces the post chain's final pass.
  enum class PostDebugView : uint32_t { none, velocity };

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

  // A glow around the bright parts of the scene, added before the tonemapping. The threshold and the soft knee work on
  // the exposed color, so a threshold of 1 selects what would clip. It is on only while bloomActive.
  struct BloomSettings {
    bool enabled = false;
    // How much of the blurred bright color is added to the scene
    float intensity = 0.05f;
    // The brightness (the largest color component) above which a color glows
    float threshold = 1.0f;
    // The width of the soft transition below the threshold, as a fraction of it, in [0, 1]
    float knee = 0.5f;
    // The footprint of the upsampling filter, in (0, s_maxBloomRadius]; larger is wider and softer
    float radius = 1.0f;
  };

  // Temporal anti-aliasing: the projection is jittered by a sub-pixel offset each frame and the frames are blended, with
  // the history reprojected by the velocity buffer. It is on only while taaActive.
  struct TaaSettings {
    bool enabled = false;
    // The share of each frame's own color in the result, in [s_minTaaCurrentWeight, s_maxTaaCurrentWeight]; a smaller
    // share is smoother and lags more
    float currentWeight = 0.1f;
  };

  // The defaults leave the scene as the 8-bit pipeline showed it: clamped, scaled by exactly 1, without bloom or
  // temporal anti-aliasing
  struct PostProcessSettings {
    TonemapOperator tonemap = TonemapOperator::clamp;
    ExposureSettings exposure;
    BloomSettings bloom;
    TaaSettings taa;
    PostDebugView debugView = PostDebugView::none;
  };

  inline constexpr float s_maxBloomRadius = 4.0f;

  inline constexpr float s_minTaaCurrentWeight = 0.02f;
  inline constexpr float s_maxTaaCurrentWeight = 0.5f;

  // Whether a view records and holds bloom: it is enabled and adds something. An intensity of 0 is off, so it records
  // no pass and builds no image.
  [[nodiscard]] constexpr bool bloomActive(const BloomSettings& bloom)
  {
    return bloom.enabled && bloom.intensity > 0.0f;
  }

  // Whether the view jitters its projection and records the temporal resolve
  [[nodiscard]] constexpr bool taaActive(const TaaSettings& taa)
  {
    return taa.enabled;
  }

  // Whether the view records a velocity pass and holds the images for it: the velocity debug view asks, and so does
  // temporal anti-aliasing, which reprojects its history with it
  [[nodiscard]] constexpr bool velocityWanted(const PostProcessSettings& settings)
  {
    return settings.debugView == PostDebugView::velocity || taaActive(settings.taa);
  }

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

  [[nodiscard]] inline bool isValidBloomSettings(const BloomSettings& b)
  {
    return std::isfinite(b.intensity) && std::isfinite(b.threshold) && std::isfinite(b.knee) && std::isfinite(b.radius)
      && b.intensity >= 0.0f && b.threshold >= 0.0f && b.knee >= 0.0f && b.knee <= 1.0f && b.radius > 0.0f
      && b.radius <= s_maxBloomRadius;
  }

  [[nodiscard]] inline bool isValidTaaSettings(const TaaSettings& t)
  {
    return std::isfinite(t.currentWeight) && t.currentWeight >= s_minTaaCurrentWeight
      && t.currentWeight <= s_maxTaaCurrentWeight;
  }

  // The EVs finite and within +-s_maxExposureEv, minEv <= maxEv, speeds finite and not negative, enums in range, the
  // bloom's values finite with intensity and threshold not negative, knee in [0, 1] and radius in
  // (0, s_maxBloomRadius], the TAA current weight in [s_minTaaCurrentWeight, s_maxTaaCurrentWeight], the debug view a
  // known one
  [[nodiscard]] inline bool isValidPostProcessSettings(const PostProcessSettings& settings)
  {
    return settings.tonemap <= TonemapOperator::khronosPbrNeutral && isValidExposureSettings(settings.exposure)
      && isValidBloomSettings(settings.bloom) && isValidTaaSettings(settings.taa)
      && settings.debugView <= PostDebugView::velocity;
  }

} // namespace vke

#endif //VKE_POSTPROCESS_H
