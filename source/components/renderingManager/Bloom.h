#ifndef VKE_BLOOM_H
#define VKE_BLOOM_H

#include "Exposure.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>

// The math of bloom and the sizes of its images, with no Vulkan, so a headless check can run it (tests/bloom). It
// mirrors shaders/post/Bloom.glsl; change both sides together.

namespace vke {

  // The image chain: level 0 is half the view's extent, and each level below is half the one above (the mip levels of
  // one image) while the next level's smaller side stays at least s_bloomMinLevelExtent, at most s_bloomMaxLevels
  // levels and at least one
  inline constexpr uint32_t s_bloomMaxLevels = 6;
  inline constexpr uint32_t s_bloomMinLevelExtent = 8;

  struct BloomExtent {
    uint32_t width = 0;
    uint32_t height = 0;

    bool operator==(const BloomExtent&) const = default;
  };

  // ceil(extent / 2), at least 1
  [[nodiscard]] constexpr uint32_t halvedBloomExtent(const uint32_t extent)
  {
    return std::max(1u, (extent + 1) / 2);
  }

  // The extent of a level of a chain over a view of this extent. Level 0 is half the view, rounded up; the levels
  // below are the mip levels of one image, which Vulkan sizes by halving rounded down, at least 1.
  [[nodiscard]] constexpr BloomExtent bloomLevelExtent(const BloomExtent view,
                                                       const uint32_t level)
  {
    const BloomExtent levelZero { halvedBloomExtent(view.width), halvedBloomExtent(view.height) };

    return { std::max(1u, levelZero.width >> level), std::max(1u, levelZero.height >> level) };
  }

  [[nodiscard]] constexpr uint32_t bloomMipCount(const BloomExtent view)
  {
    uint32_t count = 1;

    while (count < s_bloomMaxLevels)
    {
      const BloomExtent next = bloomLevelExtent(view, count);

      if (std::min(next.width, next.height) < s_bloomMinLevelExtent)
      {
        break;
      }

      ++count;
    }

    return count;
  }

  // Keeps divisions by a brightness or a knee of 0 finite
  inline constexpr float s_bloomEpsilon = 1e-5f;

  // The bloom's values stay at or below this. The upsample adds up to s_bloomMaxLevels levels, so a texel holds at most
  // s_bloomMaxLevels * s_bloomMaxValue = 49152, under the 64512 B10G11R11 holds and the 65504 of a half float.
  inline constexpr float s_bloomMaxValue = 8192.0f;

  // The 13 tap downsample (Jimenez, 2014): the four taps around the center weigh s_bloomCenterWeight together, and each
  // of the four overlapping 2 x 2 groups at the corners s_bloomCornerWeight
  inline constexpr float s_bloomCenterWeight = 0.5f;
  inline constexpr float s_bloomCornerWeight = 0.125f;

  // The 3 x 3 tent of the upsample, in 1/16ths: 1 2 1 / 2 4 2 / 1 2 1
  inline constexpr float s_bloomTentCorner = 0.0625f;
  inline constexpr float s_bloomTentEdge = 0.125f;
  inline constexpr float s_bloomTentCenter = 0.25f;

  // The filters' taps as tables, in the order of the arrays in post/Bloom.glsl: offsets in texels of the level read
  struct BloomTap {
    float x;
    float y;
    float weight;
  };

  // The 13 taps of the downsample: a b c / d e f / g h i on the 2 texel grid, then j k / l m between them. The
  // weights are the shares of the five groups (center j k l m; a b d e; b c e f; d e g h; e f h i) each tap is in.
  inline constexpr std::array<BloomTap, 13> s_bloomDownsampleTaps {{
    { -2.0f, 2.0f, s_bloomCornerWeight * 0.25f },
    { 0.0f, 2.0f, s_bloomCornerWeight * 0.5f },
    { 2.0f, 2.0f, s_bloomCornerWeight * 0.25f },
    { -2.0f, 0.0f, s_bloomCornerWeight * 0.5f },
    { 0.0f, 0.0f, s_bloomCornerWeight },
    { 2.0f, 0.0f, s_bloomCornerWeight * 0.5f },
    { -2.0f, -2.0f, s_bloomCornerWeight * 0.25f },
    { 0.0f, -2.0f, s_bloomCornerWeight * 0.5f },
    { 2.0f, -2.0f, s_bloomCornerWeight * 0.25f },
    { -1.0f, 1.0f, s_bloomCenterWeight * 0.25f },
    { 1.0f, 1.0f, s_bloomCenterWeight * 0.25f },
    { -1.0f, -1.0f, s_bloomCenterWeight * 0.25f },
    { 1.0f, -1.0f, s_bloomCenterWeight * 0.25f }
  }};

  // The 9 taps of the tent upsample: the center, the four edges, the four corners
  inline constexpr std::array<BloomTap, 9> s_bloomTentTaps {{
    { 0.0f, 0.0f, s_bloomTentCenter },
    { -1.0f, 0.0f, s_bloomTentEdge },
    { 1.0f, 0.0f, s_bloomTentEdge },
    { 0.0f, -1.0f, s_bloomTentEdge },
    { 0.0f, 1.0f, s_bloomTentEdge },
    { -1.0f, -1.0f, s_bloomTentCorner },
    { 1.0f, -1.0f, s_bloomTentCorner },
    { -1.0f, 1.0f, s_bloomTentCorner },
    { 1.0f, 1.0f, s_bloomTentCorner }
  }};

  // The share of a color of this brightness (its largest component) that glows: 0 below threshold - knee * threshold,
  // (brightness - threshold) / brightness well above it, and a quadratic ease between
  [[nodiscard]] inline float bloomThresholdWeight(const float brightness,
                                                  const float threshold,
                                                  const float knee)
  {
    const float softKnee = knee * threshold;
    float soft = std::clamp(brightness - threshold + softKnee, 0.0f, 2.0f * softKnee);

    soft = soft * soft / (4.0f * softKnee + s_bloomEpsilon);

    return std::max(soft, brightness - threshold) / std::max(brightness, s_bloomEpsilon);
  }

  // Rec. 709 luminance of a linear color
  [[nodiscard]] inline float bloomLuma(const Rgb& color)
  {
    return color[0] * s_luminanceWeights[0] + color[1] * s_luminanceWeights[1] + color[2] * s_luminanceWeights[2];
  }

  // The weight of a group of taps in the first downsample, which keeps one very bright texel from flickering through
  // the whole chain (Karis average)
  [[nodiscard]] inline float bloomKarisWeight(const float luma)
  {
    return 1.0f / (1.0f + luma);
  }

  // post/BloomPrefilter.frag's push constant block
  struct BloomPrefilterPush {
    float invDestWidth = 0.0f;
    float invDestHeight = 0.0f;
    // Nonzero: the scale is the exposure buffer's, and exposureScale is not read
    uint32_t automaticExposure = 0;
    float exposureScale = 1.0f;
    float threshold = 1.0f;
    float knee = 0.5f;
  };

  // The levels stack additively in the upsample, so their sum must fit the smallest format of a chain
  static_assert(s_bloomMaxLevels * s_bloomMaxValue < 64512.0f);

  static_assert(sizeof(BloomPrefilterPush) == 24 && offsetof(BloomPrefilterPush, automaticExposure) == 8
                && offsetof(BloomPrefilterPush, knee) == 20);

  // post/BloomDownsample.frag's push constant block
  struct BloomDownsamplePush {
    float invDestWidth = 0.0f;
    float invDestHeight = 0.0f;
  };

  static_assert(sizeof(BloomDownsamplePush) == 8);

  // post/BloomUpsample.frag's push constant block
  struct BloomUpsamplePush {
    float invDestWidth = 0.0f;
    float invDestHeight = 0.0f;
    // The tent's footprint, in texels of the level it reads
    float radius = 1.0f;
  };

  static_assert(sizeof(BloomUpsamplePush) == 12 && offsetof(BloomUpsamplePush, radius) == 8);

  // post/TonemapBloom.frag's push constant block: TonemapPush and the bloom's intensity
  struct TonemapBloomPush {
    uint32_t tonemapOperator = 0;
    uint32_t automaticExposure = 0;
    float exposureScale = 1.0f;
    uint32_t dither = 0;
    float bloomIntensity = 0.0f;
  };

  static_assert(sizeof(TonemapBloomPush) == 20 && offsetof(TonemapBloomPush, exposureScale) == 8
                && offsetof(TonemapBloomPush, dither) == 12 && offsetof(TonemapBloomPush, bloomIntensity) == 16);

} // namespace vke

#endif //VKE_BLOOM_H
