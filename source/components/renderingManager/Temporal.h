#ifndef VKE_TEMPORAL_H
#define VKE_TEMPORAL_H

#include "Exposure.h"
#include "Velocity.h"
#include <glm/common.hpp>
#include <glm/exponential.hpp>
#include <glm/ext/matrix_double4x4.hpp>
#include <glm/geometric.hpp>
#include <glm/mat4x4.hpp>
#include <glm/matrix.hpp>
#include <glm/vec2.hpp>
#include <glm/vec3.hpp>
#include <glm/vec4.hpp>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>

// The math of temporal anti-aliasing, with no Vulkan, so a headless check can run it (tests/temporal). It mirrors
// shaders/post/Temporal.glsl; change both sides together.

namespace vke {

  // The jitter cycles through this many phases of a Halton(2, 3) sequence
  inline constexpr uint32_t s_jitterPhaseCount = 8;

  // The values the resolve keeps stay within [0, s_temporalMaxValue], under the 65504 a half float holds
  inline constexpr float s_temporalMaxValue = 60000.0f;

  // Keeps the divisions by a deviation or a weight sum of 0 finite
  inline constexpr float s_temporalEpsilon = 1e-5f;

  // The history is clipped into the box of the neighborhood's mean plus and minus this many deviations
  inline constexpr float s_temporalClipSigma = 1.0f;

  // The radical inverse of index in base: the digits of index mirrored about the point, in [0, 1)
  [[nodiscard]] constexpr float radicalInverse(uint32_t index,
                                               const uint32_t base)
  {
    const float inverseBase = 1.0f / static_cast<float>(base);
    float fraction = inverseBase;
    float result = 0.0f;

    while (index > 0)
    {
      result += fraction * static_cast<float>(index % base);
      index /= base;
      fraction *= inverseBase;
    }

    return result;
  }

  // The mean of the sequence's first s_jitterPhaseCount values in a base, which the jitter subtracts so a full cycle
  // averages to exactly no offset
  [[nodiscard]] constexpr float haltonMean(const uint32_t base)
  {
    float sum = 0.0f;

    for (uint32_t index = 1; index <= s_jitterPhaseCount; ++index)
    {
      sum += radicalInverse(index, base);
    }

    return sum / static_cast<float>(s_jitterPhaseCount);
  }

  inline constexpr float s_jitterCenterX = haltonMean(2);
  inline constexpr float s_jitterCenterY = haltonMean(3);

  // The sub-pixel offset of a phase, in pixels within [-0.5, 0.5], whose mean over a cycle is 0. A positive x moves
  // the image to the right, a positive y down.
  [[nodiscard]] inline glm::vec2 jitterForPhase(const uint32_t phase)
  {
    const uint32_t index = phase % s_jitterPhaseCount + 1;

    return { radicalInverse(index, 2) - s_jitterCenterX, radicalInverse(index, 3) - s_jitterCenterY };
  }

  // The projection with the image moved by jitterPixels (right and down for positive values). Clip x and y gain
  // ndc * w with w = -z, which the z terms of the projection give: proj[2][0] and proj[2][1] lose 2 * jitter / extent,
  // since adding to them moves the image the other way. The Y flip is already in the projection, so both axes take the
  // same form. A zero jitter returns the projection itself.
  [[nodiscard]] inline glm::mat4 jitterProjection(const glm::mat4& projection,
                                                  const glm::vec2& jitterPixels,
                                                  const uint32_t width,
                                                  const uint32_t height)
  {
    if ((jitterPixels.x == 0.0f && jitterPixels.y == 0.0f) || width == 0 || height == 0)
    {
      return projection;
    }

    glm::mat4 jittered = projection;
    jittered[2][0] -= 2.0f * jitterPixels.x / static_cast<float>(width);
    jittered[2][1] -= 2.0f * jitterPixels.y / static_cast<float>(height);

    return jittered;
  }

  // What one frame of a view's temporal anti-aliasing does: whether the history it reads holds a frame, which of the
  // two history images it writes (it reads the other), and the jitter of its projection
  struct TemporalFrame {
    bool historyValid = false;
    uint32_t writeIndex = 0;
    uint32_t phase = 0;
    glm::vec2 jitter { 0.0f };
  };

  // The phase, the validity and the ping-pong index of one view's history. A new history, and one after restart(),
  // is not valid, so its first frame shows the current color alone.
  class TemporalHistory {
  public:
    // This frame's state, then the next frame's: the phase advances once per rendered frame, the images swap roles
    // and the history holds what this frame writes
    [[nodiscard]] TemporalFrame advance()
    {
      const TemporalFrame frame {
        .historyValid = m_valid,
        .writeIndex = m_writeIndex,
        .phase = m_phase,
        .jitter = jitterForPhase(m_phase)
      };

      m_valid = true;
      m_writeIndex ^= 1u;
      m_phase = (m_phase + 1) % s_jitterPhaseCount;

      return frame;
    }

    void restart()
    {
      m_valid = false;
      m_phase = 0;
    }

    [[nodiscard]] bool isValid() const
    {
      return m_valid;
    }

  private:
    bool m_valid = false;
    uint32_t m_writeIndex = 0;
    uint32_t m_phase = 0;
  };

  // post/TemporalResolve.frag's push constant block. clipToPreviousDirection takes a clip position at depth 1 of this
  // frame's unjittered view-projection to the previous frame's clip position of the same direction at infinity (see
  // skyVelocity), and worldWRow is the last row of inverse(current), the w that position has after the inverse. The
  // two blend terms follow the tonemap's: automaticExposure nonzero reads the scale the exposure pass wrote, else
  // exposureScale is it.
  struct TemporalResolvePush {
    glm::mat4 clipToPreviousDirection { 1.0f };
    glm::vec4 worldWRow { 0.0f, 0.0f, 0.0f, 1.0f };
    float currentWeight = 0.1f;
    // Nonzero: the history image holds the previous frame; zero: the output is the current color
    uint32_t historyValid = 0;
    uint32_t automaticExposure = 0;
    float exposureScale = 1.0f;
  };

  static_assert(offsetof(TemporalResolvePush, worldWRow) == 64 && offsetof(TemporalResolvePush, currentWeight) == 80
                && offsetof(TemporalResolvePush, historyValid) == 84
                && offsetof(TemporalResolvePush, automaticExposure) == 88
                && offsetof(TemporalResolvePush, exposureScale) == 92 && sizeof(TemporalResolvePush) == 96);

  // The view's exposure as the resolve's blend reads it
  struct TemporalExposure {
    bool automatic = false;
    float scale = 1.0f;
  };

  // Built in double precision. A pixel no opaque surface covers is a direction from the eye: its world position minus
  // the eye, a point at w = 0 that the camera's translation does not move. The matrix is
  // previous * A * inverse(current), where A takes a homogeneous world position (x, w) to (x - eye * w, 0).
  [[nodiscard]] inline TemporalResolvePush makeTemporalResolvePush(const glm::mat4& viewProjection,
                                                                   const glm::mat4& previousViewProjection,
                                                                   const glm::vec3& eye,
                                                                   const float currentWeight,
                                                                   const bool historyValid,
                                                                   const TemporalExposure& exposure)
  {
    const glm::dmat4 inverse = glm::inverse(glm::dmat4(viewProjection));

    glm::dmat4 toDirection(1.0);
    toDirection[3] = glm::dvec4(-glm::dvec3(eye), 0.0);

    return {
      .clipToPreviousDirection = glm::mat4(glm::dmat4(previousViewProjection) * toDirection * inverse),
      .worldWRow = glm::vec4(static_cast<float>(inverse[0][3]), static_cast<float>(inverse[1][3]),
                             static_cast<float>(inverse[2][3]), static_cast<float>(inverse[3][3])),
      .currentWeight = currentWeight,
      .historyValid = historyValid ? 1u : 0u,
      .automaticExposure = exposure.automatic ? 1u : 0u,
      .exposureScale = exposure.scale
    };
  }

  // The motion of a pixel at uv that no opaque surface covers, which sits at infinity: only the camera's rotation moves
  // it. The pixel's own current position is its uv, since a direction projects where the ray through the pixel does.
  [[nodiscard]] inline glm::vec2 skyVelocity(const glm::vec2& uv,
                                             const glm::mat4& clipToPreviousDirection,
                                             const glm::vec4& worldWRow)
  {
    const glm::vec4 clip(uv * 2.0f - 1.0f, 1.0f, 1.0f);
    const float worldW = glm::dot(worldWRow, clip);

    if (!(std::fabs(worldW) > s_velocityMinClipW))
    {
      return glm::vec2(0.0f);
    }

    return velocityFromClip(clip, clipToPreviousDirection * clip / worldW);
  }

  // NaN as 0, the rest within [0, s_temporalMaxValue]
  [[nodiscard]] inline float sanitizeTemporal(const float value)
  {
    return value > 0.0f ? std::min(value, s_temporalMaxValue) : 0.0f;
  }

  [[nodiscard]] inline glm::vec3 sanitizeTemporal(const glm::vec3& color)
  {
    return { sanitizeTemporal(color.x), sanitizeTemporal(color.y), sanitizeTemporal(color.z) };
  }

  // The reversible luma and chroma split the neighborhood box is built in: Y = (R + 2G + B) / 4, Co = (R - B) / 2,
  // Cg = (2G - R - B) / 4
  [[nodiscard]] inline glm::vec3 rgbToYCoCg(const glm::vec3& rgb)
  {
    return {
      0.25f * rgb.x + 0.5f * rgb.y + 0.25f * rgb.z,
      0.5f * rgb.x - 0.5f * rgb.z,
      -0.25f * rgb.x + 0.5f * rgb.y - 0.25f * rgb.z
    };
  }

  [[nodiscard]] inline glm::vec3 yCoCgToRgb(const glm::vec3& yCoCg)
  {
    return { yCoCg.x + yCoCg.y - yCoCg.z, yCoCg.x + yCoCg.z, yCoCg.x - yCoCg.y - yCoCg.z };
  }

  // The mean and standard deviation of nine samples, per channel
  struct NeighborhoodStats {
    glm::vec3 mean { 0.0f };
    glm::vec3 sigma { 0.0f };
  };

  [[nodiscard]] inline NeighborhoodStats neighborhoodStats(const std::array<glm::vec3, 9>& samples)
  {
    glm::vec3 sum(0.0f);
    glm::vec3 sumOfSquares(0.0f);

    for (const glm::vec3& sample : samples)
    {
      sum += sample;
      sumOfSquares += sample * sample;
    }

    const glm::vec3 mean = sum / 9.0f;
    const glm::vec3 variance = glm::max(sumOfSquares / 9.0f - mean * mean, glm::vec3(0.0f));

    return { mean, glm::sqrt(variance) };
  }

  // The history pulled toward the mean until it sits on the box of mean plus and minus s_temporalClipSigma deviations,
  // or unchanged when it is inside. It moves along the line to the mean, not channel by channel, so its hue holds.
  [[nodiscard]] inline glm::vec3 clipToNeighborhood(const glm::vec3& history,
                                                    const NeighborhoodStats& stats)
  {
    const glm::vec3 offset = history - stats.mean;
    const glm::vec3 extent = stats.sigma * s_temporalClipSigma + glm::vec3(s_temporalEpsilon);
    const glm::vec3 scaled = glm::abs(offset / extent);
    const float largest = std::max(scaled.x, std::max(scaled.y, scaled.z));

    return largest > 1.0f ? stats.mean + offset / largest : history;
  }

  // The four Catmull-Rom weights of a sample at fraction f between the middle two texels; they sum to 1
  [[nodiscard]] inline std::array<float, 4> catmullRomWeights(const float f)
  {
    return {
      f * (-0.5f + f * (1.0f - 0.5f * f)),
      1.0f + f * f * (-2.5f + 1.5f * f),
      f * (0.5f + f * (2.0f - 1.5f * f)),
      f * f * (-0.5f + 0.5f * f)
    };
  }

  // The five bilinear taps of the optimized bicubic: the center, then up, left, right and down of it. The corners'
  // weights are dropped and the rest normalized, so the taps sum to 1. The middle two texels' taps are one tap at an
  // offset of w2 / (w1 + w2) from the first, which catmullRomMiddleOffset gives.
  [[nodiscard]] inline std::array<float, 5> catmullRomTapWeights(const glm::vec2& f)
  {
    const auto x = catmullRomWeights(f.x);
    const auto y = catmullRomWeights(f.y);
    const float middleX = x[1] + x[2];
    const float middleY = y[1] + y[2];

    const std::array<float, 5> weights {
      middleX * middleY, middleX * y[0], x[0] * middleY, x[3] * middleY, middleX * y[3]
    };

    const float total = weights[0] + weights[1] + weights[2] + weights[3] + weights[4];

    return { weights[0] / total, weights[1] / total, weights[2] / total, weights[3] / total, weights[4] / total };
  }

  // Where the one tap that stands for the middle two texels sits, from the first of them, in texels
  [[nodiscard]] inline float catmullRomMiddleOffset(const float f)
  {
    const auto w = catmullRomWeights(f);

    return w[2] / (w[1] + w[2]);
  }

  // Where the five taps sit, in texels from the center of the first of the middle two texels, in the order of
  // catmullRomTapWeights: the center tap stands for the middle two texels, the others are the texels around them
  [[nodiscard]] inline std::array<glm::vec2, 5> catmullRomTapOffsets(const glm::vec2& f)
  {
    const glm::vec2 middle(catmullRomMiddleOffset(f.x), catmullRomMiddleOffset(f.y));

    return { middle, glm::vec2(middle.x, -1.0f), glm::vec2(-1.0f, middle.y), glm::vec2(2.0f, middle.y),
             glm::vec2(middle.x, 2.0f) };
  }

  // Dark values count more than bright ones, so a bright flicker does not win the blend
  [[nodiscard]] inline float temporalLumaWeight(const float luma)
  {
    return 1.0f / (1.0f + luma);
  }

  // The luminance of a color as the display sees it, after the view's exposure scale
  [[nodiscard]] inline float temporalExposedLuma(const glm::vec3& color,
                                                 const float exposureScale)
  {
    return (color.x * s_luminanceWeights[0] + color.y * s_luminanceWeights[1] + color.z * s_luminanceWeights[2])
      * exposureScale;
  }

  // The share of the current color in the result: currentWeight, scaled by how dark each side is once exposed
  [[nodiscard]] inline float temporalCurrentShare(const glm::vec3& current,
                                                  const glm::vec3& history,
                                                  const float currentWeight,
                                                  const float exposureScale)
  {
    const float currentTerm = currentWeight * temporalLumaWeight(temporalExposedLuma(current, exposureScale));
    const float historyTerm = (1.0f - currentWeight) * temporalLumaWeight(temporalExposedLuma(history, exposureScale));

    return currentTerm / std::max(currentTerm + historyTerm, s_temporalEpsilon);
  }

  [[nodiscard]] inline glm::vec3 temporalBlend(const glm::vec3& current,
                                               const glm::vec3& history,
                                               const float currentWeight,
                                               const float exposureScale)
  {
    return glm::mix(history, current, temporalCurrentShare(current, history, currentWeight, exposureScale));
  }

} // namespace vke

#endif //VKE_TEMPORAL_H
