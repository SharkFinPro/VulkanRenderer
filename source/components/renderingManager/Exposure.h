#ifndef VKE_EXPOSURE_H
#define VKE_EXPOSURE_H

#include "PostProcess.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <span>

// The math of exposure and tonemapping, with no Vulkan, so a headless check can run it (tests/exposure). It mirrors
// shaders/post/Exposure.glsl and shaders/post/Tonemap.glsl; change both sides together.

namespace vke {

  // Bin 0 holds the pixels outside the range or without light; the others split the log2 luminance range evenly
  inline constexpr uint32_t s_exposureHistogramBins = 256;
  inline constexpr float s_minLogLuminance = -12.0f;
  inline constexpr float s_maxLogLuminance = 12.0f;
  inline constexpr float s_middleGrey = 0.18f;

  // The scene color is scaled by 2^ev
  [[nodiscard]] inline float exposureScale(const float ev)
  {
    return std::exp2(ev);
  }

  [[nodiscard]] inline uint32_t luminanceBin(const float luminance)
  {
    // Also catches NaN
    if (!(luminance > 0.0f))
    {
      return 0;
    }

    const float logLuminance = std::log2(luminance);

    if (logLuminance < s_minLogLuminance)
    {
      return 0;
    }

    const float t = std::clamp((logLuminance - s_minLogLuminance) / (s_maxLogLuminance - s_minLogLuminance), 0.0f, 1.0f);
    const float logBins = static_cast<float>(s_exposureHistogramBins - 1);

    return 1 + std::min(static_cast<uint32_t>(t * logBins), s_exposureHistogramBins - 2);
  }

  // The log2 luminance in the middle of a bin other than 0
  [[nodiscard]] inline float binCenterLogLuminance(const uint32_t bin)
  {
    const float logBins = static_cast<float>(s_exposureHistogramBins - 1);

    return s_minLogLuminance + (static_cast<float>(bin) - 0.5f) / logBins * (s_maxLogLuminance - s_minLogLuminance);
  }

  // The mean log2 luminance of the pixels in bins 1 and up; the range minimum when there are none
  [[nodiscard]] inline float histogramAverageLogLuminance(const std::span<const uint32_t> bins,
                                                          const uint32_t pixelCount)
  {
    if (bins.size() != s_exposureHistogramBins || bins[0] >= pixelCount)
    {
      return s_minLogLuminance;
    }

    double weighted = 0.0;

    for (uint32_t bin = 1; bin < s_exposureHistogramBins; ++bin)
    {
      weighted += static_cast<double>(bins[bin]) * binCenterLogLuminance(bin);
    }

    return static_cast<float>(weighted / static_cast<double>(pixelCount - bins[0]));
  }

  // Moves current toward target at the rate of the direction it moves in, never past it
  [[nodiscard]] inline float adaptLogLuminance(const float current,
                                               const float target,
                                               const float deltaSeconds,
                                               const float brightenSpeed,
                                               const float darkenSpeed)
  {
    if (!(deltaSeconds > 0.0f))
    {
      return current;
    }

    const float speed = target > current ? brightenSpeed : darkenSpeed;

    return current + (target - current) * (1.0f - std::exp(-deltaSeconds * speed));
  }

  // The EV of the scale that brings the adapted luminance to middle grey, plus the compensation, within the limits
  [[nodiscard]] inline float automaticExposureEv(const float adaptedLogLuminance,
                                                 const ExposureSettings& settings)
  {
    const float ev = std::log2(s_middleGrey) - adaptedLogLuminance + settings.exposureEv;

    return std::clamp(ev, settings.minEv, settings.maxEv);
  }

  using Rgb = std::array<float, 3>;

  // Colors past what a half float holds are brought back so no operator divides infinity by infinity
  inline constexpr float s_maxTonemapInput = 65504.0f;

  [[nodiscard]] inline float tonemapReinhard(const float x)
  {
    return x / (1.0f + x);
  }

  // Narkowicz 2015, a fit of the ACES curve
  [[nodiscard]] inline float tonemapAcesFitted(const float x)
  {
    const float mapped = (x * (2.51f * x + 0.03f)) / (x * (2.43f * x + 0.59f) + 0.14f);

    return std::clamp(mapped, 0.0f, 1.0f);
  }

  inline constexpr float s_neutralStartCompression = 0.8f - 0.04f;
  inline constexpr float s_neutralDesaturation = 0.15f;

  // The Khronos PBR Neutral operator
  [[nodiscard]] inline Rgb tonemapKhronosPbrNeutral(Rgb color)
  {
    const float lowest = std::min({ color[0], color[1], color[2] });
    const float offset = lowest < 0.08f ? lowest - 6.25f * lowest * lowest : 0.04f;

    for (float& channel : color)
    {
      channel -= offset;
    }

    const float peak = std::max({ color[0], color[1], color[2] });

    if (peak < s_neutralStartCompression)
    {
      return color;
    }

    const float d = 1.0f - s_neutralStartCompression;
    const float newPeak = 1.0f - d * d / (peak + d - s_neutralStartCompression);
    const float g = 1.0f - 1.0f / (s_neutralDesaturation * (peak - newPeak) + 1.0f);

    for (float& channel : color)
    {
      const float scaled = channel * newPeak / peak;

      channel = scaled + (newPeak - scaled) * g;
    }

    return color;
  }

  // Maps a non-negative linear color to the display range [0, 1]
  [[nodiscard]] inline Rgb tonemap(const TonemapOperator op,
                                   Rgb color)
  {
    if (op == TonemapOperator::clamp)
    {
      for (float& channel : color)
      {
        channel = std::clamp(channel, 0.0f, 1.0f);
      }

      return color;
    }

    for (float& channel : color)
    {
      channel = std::clamp(channel, 0.0f, s_maxTonemapInput);
    }

    switch (op)
    {
      case TonemapOperator::reinhard:
        for (float& channel : color)
        {
          channel = tonemapReinhard(channel);
        }

        return color;
      case TonemapOperator::acesFitted:
        for (float& channel : color)
        {
          channel = tonemapAcesFitted(channel);
        }

        return color;
      default:
        break;
    }

    color = tonemapKhronosPbrNeutral(color);

    for (float& channel : color)
    {
      channel = std::clamp(channel, 0.0f, 1.0f);
    }

    return color;
  }

  // post/Tonemap.frag's push constant block
  struct TonemapPush {
    uint32_t tonemapOperator = 0;
    // Nonzero: the scale is the exposure buffer's, and exposureScale is not read
    uint32_t automaticExposure = 0;
    float exposureScale = 1.0f;
  };

  static_assert(sizeof(TonemapPush) == 12 && offsetof(TonemapPush, automaticExposure) == 4
                && offsetof(TonemapPush, exposureScale) == 8);

  // post/ExposureAverage.comp's push constant block
  struct ExposureAveragePush {
    float deltaSeconds = 0.0f;
    uint32_t pixelCount = 0;
    float minEv = 0.0f;
    float maxEv = 0.0f;
    float brightenSpeed = 0.0f;
    float darkenSpeed = 0.0f;
    float compensationEv = 0.0f;
  };

  static_assert(sizeof(ExposureAveragePush) == 28 && offsetof(ExposureAveragePush, minEv) == 8
                && offsetof(ExposureAveragePush, compensationEv) == 24);

  // The exposure buffer the average pass writes and the tonemap pass reads (std430)
  struct ExposureState {
    float adaptedLogLuminance = 0.0f;
    float scale = 1.0f;
    uint32_t initialized = 0;
  };

  static_assert(sizeof(ExposureState) == 12);

  // The histogram pass covers 64 x 64 texels per workgroup: 16 x 16 threads, each over 4 x 4 texels strided by 16
  inline constexpr uint32_t s_histogramGroupSize = 16;
  inline constexpr uint32_t s_histogramTexelsPerThread = 4;
  inline constexpr uint32_t s_histogramTileSize = s_histogramGroupSize * s_histogramTexelsPerThread;

} // namespace vke

#endif //VKE_EXPOSURE_H
