#ifndef VKE_POSTPROCESS_H
#define VKE_POSTPROCESS_H

#include "ViewRules.h"
#include <array>
#include <cmath>
#include <cstdint>

namespace vke {

  // How the HDR scene color is mapped to the display. The values match post/Tonemap.glsl.
  enum class TonemapOperator : uint32_t { clamp, reinhard, acesFitted, khronosPbrNeutral };

  enum class ExposureMode : uint32_t { manual, automatic };

  // What a view shows in place of its tonemapped image. A debug view replaces the post chain's final pass. The light
  // tile ones show the scene under a heat map of a light count (lighting/lights/LightTiles.h): the lights of each screen
  // tile, or with lightTilesWalked those a fragment there would walk. The gbuffer ones show a channel of the view's
  // G-buffer (GBuffer.h) or the depth it shares, and which pixels it does not mark.
  enum class PostDebugView : uint32_t {
    none, velocity, lightTiles, lightTilesWalked, gbufferColor, gbufferSpecular, gbufferNormal, gbufferDepth
  };

  [[nodiscard]] constexpr bool showsLightTiles(const PostDebugView debugView)
  {
    return debugView == PostDebugView::lightTiles || debugView == PostDebugView::lightTilesWalked;
  }

  [[nodiscard]] constexpr bool showsGBuffer(const PostDebugView debugView)
  {
    return debugView >= PostDebugView::gbufferColor && debugView <= PostDebugView::gbufferDepth;
  }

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

  // Temporal anti-aliasing: the projection is jittered by a sub-pixel offset each frame and the frames are blended,
  // with the history reprojected by the velocity buffer. It is on only while taaActive.
  struct TaaSettings {
    bool enabled = false;
    // The share of each frame's own color in the result, in [s_minTaaCurrentWeight, s_maxTaaCurrentWeight]; a smaller
    // share is smoother and lags more
    float currentWeight = 0.1f;
  };

  // The fog's froxel grid. low has a quarter of the columns and rows area (tiles twice as wide) and half the slices, so
  // about an eighth of the work and memory; shafts and edges in the fog get softer.
  enum class FogDetail : uint8_t { full, low };

  // Volumetric fog with light shafts: a froxel volume (Fog.h) lit by the lights, shadowed by their shadow maps or, in
  // a ray traced view, by ray queries, and composited over the scene before the rest of the post chain. It is on only
  // while fogActive.
  struct FogSettings {
    bool enabled = false;
    // Extinction per world unit at baseHeight and below
    float density = 0.005f;
    // Above baseHeight the density is density * exp(-heightFalloff * (y - baseHeight))
    float heightFalloff = 0.1f;
    float baseHeight = 0.0f;
    // Single scattering albedo, linear RGB, in [0, 1]
    std::array<float, 3> albedo { 1.0f, 1.0f, 1.0f };
    // Henyey-Greenstein g, in (-s_maxFogAnisotropy, s_maxFogAnisotropy)
    float anisotropy = 0.6f;
    // The far end of the volume in world units, bounded by the view's far plane
    float maxDistance = 100.0f;
    // Scales the sky's light scattered by the fog
    float ambientIntensity = 0.25f;
    // Changing it builds new froxel images and retires the old ones
    FogDetail detail = FogDetail::full;
  };

  // The defaults clamp and scale the scene by exactly 1, without bloom, temporal anti-aliasing or fog, and dither the
  // 8-bit result
  struct PostProcessSettings {
    TonemapOperator tonemap = TonemapOperator::clamp;
    ExposureSettings exposure;
    BloomSettings bloom;
    TaaSettings taa;
    FogSettings fog;
    PostDebugView debugView = PostDebugView::none;
    // Adds a fixed blue noise pattern of one 8-bit step to the tonemapped image, which hides banding in smooth
    // gradients. Turn it off where images are compared or a view's exact 8-bit values matter. Debug views ignore it.
    bool dither = true;
  };

  inline constexpr float s_maxBloomRadius = 4.0f;

  inline constexpr float s_maxFogDensity = 10.0f;
  inline constexpr float s_maxFogHeightFalloff = 10.0f;
  inline constexpr float s_maxFogBaseHeight = 1000000.0f;
  inline constexpr float s_maxFogAnisotropy = 0.95f;
  inline constexpr float s_maxFogDistance = 1000000.0f;
  inline constexpr float s_maxFogAmbientIntensity = 100.0f;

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

  // Whether the view records and holds fog: it is enabled and has a density
  [[nodiscard]] constexpr bool fogActive(const FogSettings& fog)
  {
    return fog.enabled && fog.density > 0.0f;
  }

  // Whether the view records the G-buffer pass and holds its images (GBuffer.h): deferred shading lights from them, and
  // the G-buffer debug views show them. shading is the effective one (effectiveShading).
  [[nodiscard]] constexpr bool gbufferWanted(const PostProcessSettings& settings,
                                             const ViewShading shading)
  {
    return shading == ViewShading::deferred || showsGBuffer(settings.debugView);
  }

  // Whether the view records the velocity prepass and holds the images for it: the velocity debug view asks, temporal
  // anti-aliasing reprojects its history with it, fog and the light tile debug views read the prepass's depth, and the
  // G-buffer shares both images
  [[nodiscard]] constexpr bool velocityWanted(const PostProcessSettings& settings,
                                              const ViewShading shading)
  {
    return settings.debugView != PostDebugView::none || taaActive(settings.taa) || fogActive(settings.fog)
      || gbufferWanted(settings, shading);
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

  // False for NaN too
  [[nodiscard]] inline bool isWithin(const float value,
                                     const float low,
                                     const float high)
  {
    return value >= low && value <= high;
  }

  [[nodiscard]] inline bool isValidFogSettings(const FogSettings& f)
  {
    const bool albedo = isWithin(f.albedo[0], 0.0f, 1.0f) && isWithin(f.albedo[1], 0.0f, 1.0f)
      && isWithin(f.albedo[2], 0.0f, 1.0f);
    const bool medium = isWithin(f.density, 0.0f, s_maxFogDensity)
      && isWithin(f.heightFalloff, 0.0f, s_maxFogHeightFalloff)
      && isWithin(f.baseHeight, -s_maxFogBaseHeight, s_maxFogBaseHeight);

    return albedo && medium && f.detail <= FogDetail::low && std::fabs(f.anisotropy) < s_maxFogAnisotropy
      && f.maxDistance > 0.0f && f.maxDistance <= s_maxFogDistance && isWithin(f.ambientIntensity, 0.0f, s_maxFogAmbientIntensity);
  }

  // The EVs finite and within +-s_maxExposureEv, minEv <= maxEv, speeds finite and not negative, enums in range, the
  // bloom's values finite with intensity and threshold not negative, knee in [0, 1] and radius in
  // (0, s_maxBloomRadius], the TAA current weight in [s_minTaaCurrentWeight, s_maxTaaCurrentWeight], the fog's values
  // finite and in their ranges (FogSettings), the debug view a known one
  [[nodiscard]] inline bool isValidPostProcessSettings(const PostProcessSettings& settings)
  {
    return settings.tonemap <= TonemapOperator::khronosPbrNeutral && isValidExposureSettings(settings.exposure)
      && isValidBloomSettings(settings.bloom) && isValidTaaSettings(settings.taa) && isValidFogSettings(settings.fog)
      && settings.debugView <= PostDebugView::gbufferDepth;
  }

} // namespace vke

#endif //VKE_POSTPROCESS_H
