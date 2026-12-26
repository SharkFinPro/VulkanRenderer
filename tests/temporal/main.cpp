// Headless checks of temporal anti-aliasing: the jitter sequence and its projection offset, the history's bookkeeping,
// the resolve's math (Temporal.h, mirrored by shaders/post/Temporal.glsl), the settings rules, and the shader constants
// and push block the C++ side mirrors. No engine, no GPU: ctest runs this.
#include "components/renderingManager/PostProcess.h"
#include "components/renderingManager/Temporal.h"
#include <glm/gtc/matrix_transform.hpp>
#include <glm/matrix.hpp>
#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <iostream>
#include <limits>
#include <regex>
#include <sstream>
#include <string>
#include <vector>

namespace {

  using namespace vke;

  int g_checks = 0;
  int g_failures = 0;

  void check(const bool condition,
             const char* name)
  {
    ++g_checks;

    if (!condition)
    {
      ++g_failures;
      std::cout << "FAIL: " << name << '\n';
    }
  }

  bool nearly(const float a,
              const float b,
              const float tolerance = 1e-5f)
  {
    return std::fabs(a - b) <= tolerance;
  }

  bool nearly(const glm::vec3& a,
              const glm::vec3& b,
              const float tolerance = 1e-5f)
  {
    return glm::length(a - b) <= tolerance;
  }

  bool nearly(const glm::vec2& a,
              const glm::vec2& b,
              const float tolerance = 1e-5f)
  {
    return glm::length(a - b) <= tolerance;
  }

  // The engine's projection: Vulkan's 0..1 depth, y flipped (RenderInfo::getProjectionMatrix)
  glm::mat4 projection(const float aspect = 16.0f / 9.0f)
  {
    glm::mat4 result = glm::perspective(glm::radians(60.0f), aspect, 0.1f, 100.0f);
    result[1][1] *= -1.0f;

    return result;
  }

  void testHaltonSequence()
  {
    // The first eight values of the base 2 and base 3 sequences
    constexpr std::array base2 { 0.5f, 0.25f, 0.75f, 0.125f, 0.625f, 0.375f, 0.875f, 0.0625f };
    constexpr std::array base3 { 1.0f / 3.0f, 2.0f / 3.0f, 1.0f / 9.0f, 4.0f / 9.0f, 7.0f / 9.0f, 2.0f / 9.0f,
                                 5.0f / 9.0f, 8.0f / 9.0f };

    bool matches = true;

    for (uint32_t i = 0; i < 8; ++i)
    {
      matches = matches && nearly(radicalInverse(i + 1, 2), base2[i]) && nearly(radicalInverse(i + 1, 3), base3[i]);
    }

    check(matches, "the radical inverse gives the Halton values in bases 2 and 3");
    check(radicalInverse(0, 2) == 0.0f, "index 0 is 0");

    glm::vec2 sum(0.0f);
    bool inRange = true;
    bool distinct = true;

    for (uint32_t phase = 0; phase < s_jitterPhaseCount; ++phase)
    {
      const glm::vec2 jitter = jitterForPhase(phase);

      sum += jitter;
      inRange = inRange && std::fabs(jitter.x) <= 0.5f && std::fabs(jitter.y) <= 0.5f;

      for (uint32_t other = phase + 1; other < s_jitterPhaseCount; ++other)
      {
        distinct = distinct && jitterForPhase(other) != jitter;
      }
    }

    check(nearly(sum, glm::vec2(0.0f), 1e-5f), "a cycle of the jitter averages to no offset");
    check(inRange, "the jitter stays within half a pixel");
    check(distinct, "the phases of a cycle are all different");
    check(jitterForPhase(0) == jitterForPhase(s_jitterPhaseCount) && jitterForPhase(3) == jitterForPhase(11),
          "the phase wraps");
  }

  // The ndc position of a view space point
  glm::vec2 ndcOf(const glm::mat4& projectionMatrix,
                  const glm::vec3& viewPoint)
  {
    const glm::vec4 clip = projectionMatrix * glm::vec4(viewPoint, 1.0f);

    return glm::vec2(clip.x, clip.y) / clip.w;
  }

  struct JitterCase {
    glm::vec2 jitter;
    uint32_t width;
    uint32_t height;
    const char* name;
  };

  void testJitterProjection()
  {
    const std::array cases {
      JitterCase { { 0.25f, 0.0f }, 1920, 1080, "a jitter right moves the image right" },
      JitterCase { { 0.0f, 0.25f }, 1920, 1080, "a jitter down moves the image down" },
      JitterCase { { -0.4f, 0.3f }, 800, 600, "a mixed jitter moves it by both" },
      JitterCase { { 0.5f, -0.5f }, 3840, 2160, "a jitter of half a pixel at 4K" }
    };

    const glm::mat4 base = projection(16.0f / 9.0f);

    for (const JitterCase& c : cases)
    {
      const glm::mat4 jittered = jitterProjection(base, c.jitter, c.width, c.height);
      bool moved = true;
      bool depthKept = true;

      for (const glm::vec3& point : { glm::vec3(0.0f, 0.0f, -10.0f), glm::vec3(2.0f, 1.0f, -5.0f),
                                       glm::vec3(-3.0f, 0.5f, -50.0f) })
      {
        // ndc y grows downward in Vulkan, like the image's rows, so a positive pixel jitter adds to both
        const glm::vec2 expected = glm::vec2(2.0f * c.jitter.x / static_cast<float>(c.width),
                                             2.0f * c.jitter.y / static_cast<float>(c.height));

        moved = moved && nearly(ndcOf(jittered, point) - ndcOf(base, point), expected, 1e-5f);

        const glm::vec4 a = base * glm::vec4(point, 1.0f);
        const glm::vec4 b = jittered * glm::vec4(point, 1.0f);

        depthKept = depthKept && a.z == b.z && a.w == b.w;
      }

      check(moved, c.name);
      check(depthKept, "the jitter leaves depth and w alone");
    }

    const glm::mat4 same = jitterProjection(base, glm::vec2(0.0f), 1920, 1080);

    check(std::memcmp(&same, &base, sizeof(glm::mat4)) == 0, "a zero jitter returns the projection bit for bit");

    const glm::mat4 noExtent = jitterProjection(base, glm::vec2(0.3f), 0, 1080);

    check(std::memcmp(&noExtent, &base, sizeof(glm::mat4)) == 0, "a view with no extent is left alone");
  }

  void testHistory()
  {
    TemporalHistory history;

    const TemporalFrame first = history.advance();
    const TemporalFrame second = history.advance();
    const TemporalFrame third = history.advance();

    check(!first.historyValid && second.historyValid && third.historyValid, "the first frame has no history");
    check(first.writeIndex == 0 && second.writeIndex == 1 && third.writeIndex == 0, "the images swap roles each frame");
    check(first.phase == 0 && second.phase == 1 && third.phase == 2, "the phase advances once per frame");
    check(first.jitter == jitterForPhase(0) && second.jitter == jitterForPhase(1),
          "the frame carries its phase's jitter");

    for (uint32_t i = 3; i < 2 * s_jitterPhaseCount + 1; ++i)
    {
      static_cast<void>(history.advance());
    }

    const TemporalFrame wrapped = history.advance();

    check(wrapped.phase == (2 * s_jitterPhaseCount + 1) % s_jitterPhaseCount, "the phase cycles through the sequence");

    history.restart();

    const TemporalFrame restarted = history.advance();

    check(!restarted.historyValid && restarted.phase == 0,
          "a restart makes the history invalid and starts the jitter over");
    check(history.isValid(), "the frame after a restart leaves a valid history behind");
    check(history.advance().historyValid, "the history is valid again the frame after");
  }

  void testYCoCg()
  {
    const std::array colors {
      glm::vec3(0.0f), glm::vec3(1.0f), glm::vec3(1.0f, 0.0f, 0.0f), glm::vec3(0.0f, 1.0f, 0.0f),
      glm::vec3(0.0f, 0.0f, 1.0f), glm::vec3(0.3f, 0.7f, 0.1f), glm::vec3(12.0f, 0.5f, 400.0f)
    };

    bool roundTrips = true;

    for (const glm::vec3& color : colors)
    {
      roundTrips = roundTrips && nearly(yCoCgToRgb(rgbToYCoCg(color)), color, 1e-3f * (1.0f + glm::length(color)));
    }

    check(roundTrips, "YCoCg and back returns the color");
    check(nearly(rgbToYCoCg(glm::vec3(0.6f)), glm::vec3(0.6f, 0.0f, 0.0f)), "a grey has luma and no chroma");
    check(nearly(rgbToYCoCg(glm::vec3(1.0f, 0.0f, 0.0f)), glm::vec3(0.25f, 0.5f, -0.25f)),
          "the red is Y 1/4, Co 1/2, Cg -1/4");
  }

  // The nine samples of a box, mean 0 and a deviation of 1 in each channel
  std::array<glm::vec3, 9> unitSamples()
  {
    std::array<glm::vec3, 9> samples;

    for (std::size_t i = 0; i < samples.size(); ++i)
    {
      samples[i] = glm::vec3(i < 4 ? 1.0f : (i < 8 ? -1.0f : 0.0f));
    }

    return samples;
  }

  void testNeighborhoodAndClip()
  {
    const NeighborhoodStats flat = neighborhoodStats({ glm::vec3(2.0f), glm::vec3(2.0f), glm::vec3(2.0f),
                                                       glm::vec3(2.0f), glm::vec3(2.0f), glm::vec3(2.0f),
                                                       glm::vec3(2.0f), glm::vec3(2.0f), glm::vec3(2.0f) });

    check(nearly(flat.mean, glm::vec3(2.0f)) && nearly(flat.sigma, glm::vec3(0.0f), 1e-3f),
          "equal samples have their value as the mean and no deviation");

    const NeighborhoodStats unit = neighborhoodStats(unitSamples());

    check(nearly(unit.mean, glm::vec3(0.0f)) && nearly(unit.sigma, glm::vec3(std::sqrt(8.0f / 9.0f))),
          "the mean and the deviation of a known set");

    const glm::vec3 inside(0.3f, -0.5f, 0.2f);

    check(clipToNeighborhood(inside, unit) == inside, "a history inside the box is unchanged");
    check(clipToNeighborhood(unit.mean, unit) == unit.mean, "the mean is unchanged");

    const glm::vec3 outside(4.0f, 1.0f, -2.0f);
    const glm::vec3 clipped = clipToNeighborhood(outside, unit);
    const glm::vec3 extent = unit.sigma * s_temporalClipSigma;
    const glm::vec3 scaled = glm::abs((clipped - unit.mean) / extent);

    check(nearly(std::max(scaled.x, std::max(scaled.y, scaled.z)), 1.0f, 1e-3f), "a history outside lands on the box");
    check(nearly(glm::normalize(clipped - unit.mean), glm::normalize(outside - unit.mean), 1e-4f),
          "the clip moves along the line to the mean, so the hue holds");

    NeighborhoodStats still;
    still.mean = glm::vec3(1.0f);

    check(nearly(clipToNeighborhood(glm::vec3(5.0f, 1.0f, 1.0f), still), glm::vec3(1.0f), 1e-3f),
          "with no deviation everything clips to the mean");
  }

  void testKnownNeighborhood()
  {
    // A center of 5 among eight 1s: the mean is 13 / 9 and the variance (25 + 8) / 9 - (13 / 9)^2 = 128 / 81
    std::array<glm::vec3, 9> samples;
    samples.fill(glm::vec3(1.0f, 0.0f, 2.0f));
    samples[4] = glm::vec3(5.0f, 0.0f, 2.0f);

    const NeighborhoodStats stats = neighborhoodStats(samples);

    check(nearly(stats.mean, glm::vec3(13.0f / 9.0f, 0.0f, 2.0f)), "the mean of a known 3 x 3 neighborhood");
    check(nearly(stats.sigma, glm::vec3(std::sqrt(128.0f) / 9.0f, 0.0f, 0.0f), 1e-3f),
          "the deviation of a known 3 x 3 neighborhood");
  }

  float sumOf(const std::array<float, 4>& weights)
  {
    return weights[0] + weights[1] + weights[2] + weights[3];
  }

  float sumOf(const std::array<float, 5>& weights)
  {
    return weights[0] + weights[1] + weights[2] + weights[3] + weights[4];
  }

  void testCatmullRomSums()
  {
    bool sumsToOne = true;
    bool tapsSumToOne = true;
    bool offsetInside = true;

    for (int i = 0; i <= 20; ++i)
    {
      const float f = static_cast<float>(i) / 20.0f;

      sumsToOne = sumsToOne && nearly(sumOf(catmullRomWeights(f)), 1.0f);
      tapsSumToOne = tapsSumToOne && nearly(sumOf(catmullRomTapWeights(glm::vec2(f, 1.0f - f))), 1.0f);
      offsetInside = offsetInside && catmullRomMiddleOffset(f) >= 0.0f && catmullRomMiddleOffset(f) <= 1.0f;
    }

    check(sumsToOne, "the Catmull-Rom weights sum to 1");
    check(tapsSumToOne, "the five taps' weights sum to 1");
    check(offsetInside, "the middle tap sits between its two texels");
  }

  // A smooth texture that is not symmetric in x and y
  float texelValue(const int x,
                   const int y)
  {
    return std::sin(0.7f * static_cast<float>(x)) + std::cos(1.3f * static_cast<float>(y))
      + 0.05f * static_cast<float>(x * y);
  }

  // The bilinear sample at a position in texels, whose texel centers are at integers plus a half
  float bilinear(const glm::vec2& position)
  {
    const glm::vec2 corner = position - 0.5f;
    const glm::vec2 base = glm::floor(corner);
    const glm::vec2 t = corner - base;
    const int x = static_cast<int>(base.x);
    const int y = static_cast<int>(base.y);

    return glm::mix(glm::mix(texelValue(x, y), texelValue(x + 1, y), t.x),
                    glm::mix(texelValue(x, y + 1), texelValue(x + 1, y + 1), t.x), t.y);
  }

  // The filter the five taps of the shader make, from the first of the middle two texels' center
  float fiveTapFilter(const glm::vec2& firstCenter,
                      const glm::vec2& f)
  {
    const auto weights = catmullRomTapWeights(f);
    const auto offsets = catmullRomTapOffsets(f);
    float sum = 0.0f;

    for (std::size_t i = 0; i < weights.size(); ++i)
    {
      sum += weights[i] * bilinear(firstCenter + offsets[i]);
    }

    return sum;
  }

  // The same filter from the 4 x 4 Catmull-Rom weights, the four corners dropped and the rest normalized
  float cornerlessFilter(const glm::vec2& firstCenter,
                         const glm::vec2& f)
  {
    const auto weightsX = catmullRomWeights(f.x);
    const auto weightsY = catmullRomWeights(f.y);
    const int firstX = static_cast<int>(firstCenter.x - 0.5f);
    const int firstY = static_cast<int>(firstCenter.y - 0.5f);
    float sum = 0.0f;
    float total = 0.0f;

    for (int j = 0; j < 4; ++j)
    {
      for (int i = 0; i < 4; ++i)
      {
        if ((i == 0 || i == 3) && (j == 0 || j == 3))
        {
          continue;
        }

        sum += weightsX[i] * weightsY[j] * texelValue(firstX + i - 1, firstY + j - 1);
        total += weightsX[i] * weightsY[j];
      }
    }

    return sum / total;
  }

  void testCatmullRom()
  {
    testCatmullRomSums();

    const auto atTexel = catmullRomWeights(0.0f);
    const auto atHalf = catmullRomWeights(0.5f);
    const auto taps = catmullRomTapWeights(glm::vec2(0.0f));

    check(nearly(atTexel[0], 0.0f) && nearly(atTexel[1], 1.0f) && nearly(atTexel[2], 0.0f) && nearly(atTexel[3], 0.0f),
          "on a texel the filter is that texel");
    check(nearly(atHalf[0], atHalf[3]) && nearly(atHalf[1], atHalf[2]) && atHalf[0] < 0.0f,
          "between texels it is symmetric with negative outer lobes");
    check(nearly(taps[0], 1.0f), "on a texel the center tap has all the weight");

    bool matches = true;

    for (int i = 0; i <= 10; ++i)
    {
      for (int j = 0; j <= 10; ++j)
      {
        const glm::vec2 f(static_cast<float>(i) / 10.0f, static_cast<float>(j) / 10.0f);

        const glm::vec2 firstCenter(10.5f, 7.5f);

        matches = matches && nearly(fiveTapFilter(firstCenter, f), cornerlessFilter(firstCenter, f), 1e-4f);
      }
    }

    check(matches, "the five taps, their offsets and weights, make the 4 x 4 filter without its corners");
  }

  void testBlend()
  {
    const glm::vec3 grey(0.5f);
    const glm::vec3 history(0.2f);

    check(nearly(temporalCurrentShare(grey, grey, 0.1f, 1.0f), 0.1f), "equal colors share by the weight alone");
    check(nearly(temporalBlend(grey, grey, 0.1f, 1.0f), grey), "blending a color with itself is that color");
    check(temporalCurrentShare(glm::vec3(50.0f), history, 0.1f, 1.0f)
          < temporalCurrentShare(history, history, 0.1f, 1.0f), "a bright current color weighs less, against flicker");
    check(temporalCurrentShare(grey, glm::vec3(50.0f), 0.1f, 1.0f) > 0.1f, "a bright history weighs less too");

    bool inRange = true;

    for (const float weight : { s_minTaaCurrentWeight, 0.1f, s_maxTaaCurrentWeight })
    {
      const float share = temporalCurrentShare(grey, history, weight, 1.0f);
      inRange = inRange && share > 0.0f && share < 1.0f;
    }

    check(inRange, "the share stays inside (0, 1) for the valid weights");
    check(temporalCurrentShare(glm::vec3(0.0f), glm::vec3(0.0f), 0.1f, 1.0f) == 0.1f, "black blends by the weight");
  }

  void testBlendExposure()
  {
    const glm::vec3 current(2.0f);
    const glm::vec3 history(0.2f);

    check(nearly(temporalCurrentShare(current * 40.0f, history * 40.0f, 0.1f, 0.025f),
                 temporalCurrentShare(current, history, 0.1f, 1.0f), 1e-6f),
          "a scene 40 times brighter at a 40 times lower exposure blends the same");
    check(temporalCurrentShare(current, history, 0.1f, 0.01f) > temporalCurrentShare(current, history, 0.1f, 1.0f)
          && temporalCurrentShare(current, history, 0.1f, 1.0f) > temporalCurrentShare(current, history, 0.1f, 100.0f),
          "a brighter exposure gives a brighter current color less of the blend");
    check(temporalCurrentShare(current, history, 0.1f, 0.0f) == 0.1f,
          "an exposure of 0 shows nothing, so the weight alone");
    check(nearly(temporalExposedLuma(glm::vec3(1.0f), 3.0f), 3.0f * temporalExposedLuma(glm::vec3(1.0f), 1.0f)),
          "the exposed luma scales with the exposure");
  }

  void testSanitize()
  {
    const float nan = std::numeric_limits<float>::quiet_NaN();
    const float inf = std::numeric_limits<float>::infinity();
    const glm::vec3 cleaned = sanitizeTemporal(glm::vec3(nan, inf, -3.0f));

    check(cleaned.x == 0.0f && cleaned.y == s_temporalMaxValue && cleaned.z == 0.0f,
          "NaN and negative values become 0 and infinity the cap");

    const glm::vec3 blended = temporalBlend(sanitizeTemporal(glm::vec3(inf)), sanitizeTemporal(glm::vec3(nan)),
                                            0.1f, 1.0f);

    check(std::isfinite(blended.x) && blended.x <= s_temporalMaxValue, "a sanitized blend is finite");
  }

  // A camera at eye looking along direction, as the engine's views are
  glm::mat4 viewOf(const glm::vec3& eye,
                   const glm::vec3& direction)
  {
    return glm::lookAt(eye, eye + direction, glm::vec3(0, 1, 0));
  }

  // The previous uv of the direction through a pixel, from first principles: the world direction, seen by the previous
  // camera's rotation alone
  glm::vec2 skyPreviousUv(const glm::vec2& uv,
                          const glm::mat4& currentView,
                          const glm::mat4& previousView)
  {
    const glm::vec4 farPoint = glm::inverse(projection()) * glm::vec4(uv * 2.0f - 1.0f, 1.0f, 1.0f);
    const glm::vec3 worldDirection = glm::transpose(glm::mat3(currentView)) * (glm::vec3(farPoint) / farPoint.w);
    const glm::vec4 previousClip = projection() * glm::vec4(glm::mat3(previousView) * worldDirection, 1.0f);

    return glm::vec2(previousClip) / previousClip.w * 0.5f + 0.5f;
  }

  // The pose of a camera in one frame
  struct Pose {
    glm::vec3 eye;
    glm::vec3 direction;
  };

  // Whether the sky velocity of the push built from two poses is uv minus the first principles previous uv, at several
  // pixels, and the largest motion it showed
  bool skyMatches(const Pose& previous,
                  const Pose& current,
                  float& largest)
  {
    const glm::mat4 currentView = viewOf(current.eye, current.direction);
    const glm::mat4 previousView = viewOf(previous.eye, previous.direction);
    const TemporalResolvePush push = makeTemporalResolvePush(projection() * currentView, projection() * previousView,
                                                             current.eye, 0.1f, true, {});
    bool matches = true;

    for (const glm::vec2& uv : { glm::vec2(0.5f), glm::vec2(0.1f, 0.8f), glm::vec2(0.9f, 0.2f), glm::vec2(0.02f) })
    {
      const glm::vec2 velocity = skyVelocity(uv, push.clipToPreviousDirection, push.worldWRow);

      matches = matches && nearly(uv - velocity, skyPreviousUv(uv, currentView, previousView), 1e-4f);
      largest = std::max(largest, glm::length(velocity));
    }

    return matches;
  }

  void testSkyReprojection()
  {
    const glm::vec3 forward(0.2f, 0.0f, -1.0f);
    float translation = 0.0f;
    float rotation = 0.0f;
    float both = 0.0f;
    float far = 0.0f;

    check(skyMatches({ { -5.0f, 4.0f, 9.0f }, forward }, { { 3.0f, 1.0f, 2.0f }, forward }, translation),
          "the sky velocity of a translation is the one first principles give");
    check(translation < 1e-4f, "a pure translation gives the sky no velocity");
    check(skyMatches({ { 3.0f, 1.0f, 2.0f }, { 0.3f, 0.05f, -1.0f } }, { { 3.0f, 1.0f, 2.0f }, forward }, rotation),
          "the sky velocity of a rotation is the one first principles give");
    check(rotation > 1e-2f, "a rotation moves the sky");
    check(skyMatches({ { -5.0f, 4.0f, 9.0f }, { 0.3f, 0.05f, -1.0f } }, { { 3.0f, 1.0f, 2.0f }, forward }, both),
          "a rotation with a translation moves the sky by the rotation alone");
    check(nearly(both, rotation, 2e-3f), "a translation adds nothing to a rotation's sky velocity");
    check(skyMatches({ { 2000.0f, 100.0f, -3000.0f }, { 0.3f, 0.05f, -1.0f } },
                     { { 2003.0f, 101.0f, -2998.0f }, forward }, far),
          "far from the origin the sky velocity is still the rotation's");

    const glm::mat4 still = projection() * viewOf(glm::vec3(1.0f, 2.0f, 3.0f), forward);
    const TemporalResolvePush push = makeTemporalResolvePush(still, still, glm::vec3(1.0f, 2.0f, 3.0f), 0.25f, false,
                                                             { true, 2.0f });

    check(nearly(skyVelocity(glm::vec2(0.3f, 0.6f), push.clipToPreviousDirection, push.worldWRow), glm::vec2(0.0f),
                 1e-4f), "a still camera has no motion at depth 1");
    check(push.currentWeight == 0.25f && push.historyValid == 0, "the push carries the weight and the validity");
    check(push.automaticExposure == 1 && push.exposureScale == 2.0f, "the push carries the exposure");
    check(makeTemporalResolvePush(still, still, glm::vec3(0.0f), 0.25f, true, {}).historyValid == 1,
          "a valid history is flagged 1");

    const TemporalResolvePush singular = makeTemporalResolvePush(glm::mat4(0.0f), still, glm::vec3(0.0f), 0.1f, true,
                                                                 {});

    check(skyVelocity(glm::vec2(0.5f), singular.clipToPreviousDirection, singular.worldWRow) == glm::vec2(0.0f),
          "a matrix that cannot be inverted gives no motion");
  }

  void testSettings()
  {
    PostProcessSettings settings;

    check(!settings.taa.enabled && settings.taa.currentWeight == 0.1f && isValidPostProcessSettings(settings),
          "TAA is off by default, with a weight of 0.1");
    check(!taaActive(settings.taa) && !velocityWanted(settings, ViewShading::forward),
          "a view without TAA wants no velocity");

    settings.taa.enabled = true;

    check(taaActive(settings.taa) && velocityWanted(settings, ViewShading::forward), "TAA is active and wants velocity");

    settings.taa.enabled = false;
    settings.debugView = PostDebugView::velocity;

    check(velocityWanted(settings, ViewShading::forward), "the velocity debug view still wants velocity");

    const float nan = std::numeric_limits<float>::quiet_NaN();
    const float inf = std::numeric_limits<float>::infinity();
    const std::array<float, 8> weights { s_minTaaCurrentWeight, 0.1f, s_maxTaaCurrentWeight, 0.01f, 0.51f, nan, inf,
                                         -0.1f };
    const std::array<bool, 8> valid { true, true, true, false, false, false, false, false };
    bool matches = true;

    for (std::size_t i = 0; i < weights.size(); ++i)
    {
      TaaSettings taa;
      taa.currentWeight = weights[i];

      PostProcessSettings all;
      all.taa = taa;

      matches = matches && isValidTaaSettings(taa) == valid[i] && isValidPostProcessSettings(all) == valid[i];
    }

    check(matches, "the current weight must lie in [0.02, 0.5]");
    check(s_minTaaCurrentWeight == 0.02f && s_maxTaaCurrentWeight == 0.5f, "the documented bounds");
  }

  std::string readFile(const char* path)
  {
    std::ifstream file(path);
    std::stringstream buffer;
    buffer << file.rdbuf();

    return buffer.str();
  }

  // The value of `#define name value`; empty when it is not defined
  std::string defineValue(const std::string& text,
                          const std::string& name)
  {
    const std::regex pattern("#define\\s+" + name + "\\s+(-?[0-9.]+?)u?\\s*(\\n|\\r|$)");
    std::smatch match;

    return std::regex_search(text, match, pattern) ? match[1].str() : std::string {};
  }

  bool defineEquals(const std::string& text,
                    const char* name,
                    const float value)
  {
    const std::string found = defineValue(text, name);

    return !found.empty() && std::fabs(std::stof(found) - value) < 1e-9f + std::fabs(value) * 1e-6f;
  }

  // The text without whitespace, so a check does not depend on the layout
  std::string squash(const std::string& text)
  {
    std::string result;

    for (const char c : text)
    {
      if (!std::isspace(static_cast<unsigned char>(c)))
      {
        result += c;
      }
    }

    return result;
  }

  bool contains(const std::string& text,
                const char* part)
  {
    return squash(text).find(squash(part)) != std::string::npos;
  }

  // Where the part first is in the text, or npos
  std::size_t positionOf(const std::string& text,
                         const char* part)
  {
    return squash(text).find(squash(part));
  }

  void testShaderConstants()
  {
    const std::string glsl = readFile(VKE_TEMPORAL_GLSL);

    check(!glsl.empty(), "Temporal.glsl is readable");
    check(defineEquals(glsl, "TEMPORAL_MAX_VALUE", s_temporalMaxValue), "TEMPORAL_MAX_VALUE");
    check(defineEquals(glsl, "TEMPORAL_EPSILON", s_temporalEpsilon), "TEMPORAL_EPSILON");
    check(defineEquals(glsl, "TEMPORAL_CLIP_SIGMA", s_temporalClipSigma), "TEMPORAL_CLIP_SIGMA");
  }

  void testShaderFunctions()
  {
    const std::string glsl = readFile(VKE_TEMPORAL_GLSL);

    check(contains(glsl, "0.25 * rgb.r + 0.5 * rgb.g + 0.25 * rgb.b") && contains(glsl, "0.5 * rgb.r - 0.5 * rgb.b")
          && contains(glsl, "-0.25 * rgb.r + 0.5 * rgb.g - 0.25 * rgb.b"), "the YCoCg transform");
    check(contains(glsl, "vec3(ycc.x + ycc.y - ycc.z, ycc.x + ycc.z, ycc.x - ycc.y - ycc.z)"),
          "the inverse YCoCg transform");
    check(contains(glsl, "f * (-0.5 + f * (1.0 - 0.5 * f))") && contains(glsl, "1.0 + f * f * (-2.5 + 1.5 * f)")
          && contains(glsl, "f * (0.5 + f * (2.0 - 1.5 * f))") && contains(glsl, "f * f * (-0.5 + 0.5 * f)"),
          "the Catmull-Rom weights");
    check(contains(glsl, "clamp(mix(color, vec3(0.0), isnan(color)), 0.0, TEMPORAL_MAX_VALUE)"),
          "the sanitize: NaN as 0, the rest within the cap");
    check(contains(glsl, "float largest = max(scaled.x, max(scaled.y, scaled.z));")
          && contains(glsl, "largest > 1.0 ? mean + offset / largest : history"), "the clip to the box");
    check(contains(glsl, "vec3 extent = sigma * TEMPORAL_CLIP_SIGMA + vec3(TEMPORAL_EPSILON);"),
          "the box's extent");
  }

  void testShaderBlend()
  {
    const std::string glsl = readFile(VKE_TEMPORAL_GLSL);

    check(contains(glsl, "1.0 / (1.0 + luma)"), "the luma weight");
    check(contains(glsl, "dot(color, vec3(EXPOSURE_LUMINANCE_WEIGHT_R, EXPOSURE_LUMINANCE_WEIGHT_G, "
                         "EXPOSURE_LUMINANCE_WEIGHT_B)) * exposureScale"), "the luma is the exposed one");
    check(contains(glsl, "currentWeight * temporalLumaWeight(temporalExposedLuma(current, exposureScale))")
          && contains(glsl, "(1.0 - currentWeight) * temporalLumaWeight(temporalExposedLuma(history, exposureScale))"),
          "each side's term weighs its exposed luma");
    check(contains(glsl, "currentTerm / max(currentTerm + historyTerm, TEMPORAL_EPSILON)"), "the share of the current");
    check(contains(glsl, "clipToPreviousDirection * clip / worldW") && contains(glsl, "dot(worldWRow, clip)")
          && contains(glsl, "vec4(uv * 2.0 - 1.0, 1.0, 1.0)"), "the sky velocity");
  }

  // Whether the five tap fetches are in the order of catmullRomTapOffsets
  bool tapsAreInOrder(const std::string& frag)
  {
    const std::array<const char*, 5> order {
      "texture(historyImage, middle).rgb * centerWeight",
      "texture(historyImage, vec2(middle.x, before.y)).rgb * upWeight",
      "texture(historyImage, vec2(before.x, middle.y)).rgb * leftWeight",
      "texture(historyImage, vec2(after.x, middle.y)).rgb * rightWeight",
      "texture(historyImage, vec2(middle.x, after.y)).rgb * downWeight"
    };
    std::size_t last = 0;

    for (const char* tap : order)
    {
      const std::size_t position = positionOf(frag, tap);

      if (position == std::string::npos || position < last)
      {
        return false;
      }

      last = position;
    }

    return true;
  }

  // The five taps of the history filter: the offsets, their order and their weights, as catmullRomTapOffsets and
  // catmullRomTapWeights have them
  void testShaderHistoryTaps()
  {
    const std::string frag = readFile(VKE_TEMPORAL_RESOLVE_FRAG);

    check(contains(frag, "firstCenter = floor(samplePosition - 0.5) + 0.5;")
          && contains(frag, "f = samplePosition - firstCenter;"),
          "the history filter's first texel center and fraction");
    check(contains(frag, "middleWeights = vec2(weightsX.y + weightsX.z, weightsY.y + weightsY.z);")
          && contains(frag, "middleOffset = vec2(weightsX.z, weightsY.z) / middleWeights;"),
          "the middle tap's offset is w2 / (w1 + w2)");
    check(contains(frag, "before = (firstCenter - 1.0) / size;")
          && contains(frag, "after = (firstCenter + 2.0) / size;")
          && contains(frag, "middle = (firstCenter + middleOffset) / size;"), "the taps' offsets in texels");
  }

  void testShaderHistoryWeights()
  {
    const std::string frag = readFile(VKE_TEMPORAL_RESOLVE_FRAG);

    check(contains(frag, "centerWeight = middleWeights.x * middleWeights.y;")
          && contains(frag, "upWeight = middleWeights.x * weightsY.x;")
          && contains(frag, "leftWeight = weightsX.x * middleWeights.y;")
          && contains(frag, "rightWeight = weightsX.w * middleWeights.y;")
          && contains(frag, "downWeight = middleWeights.x * weightsY.w;"), "the taps' weights");

    check(tapsAreInOrder(frag), "the taps are the center, up, left, right and down, in that order");
    check(contains(frag, "return temporalSanitize(sum / (centerWeight + upWeight + leftWeight + rightWeight "
                         "+ downWeight));"), "the taps are normalized and sanitized");
  }

  // The resolve's flow: the early exit, the neighborhood, the velocity, the history's place, the blend
  void testShaderResolveFlow()
  {
    const std::string frag = readFile(VKE_TEMPORAL_RESOLVE_FRAG);

    const std::size_t exit = positionOf(frag, "if (pc.historyValid == 0u) { outColor = vec4(current, "
                                              "currentTexel.a); return; }");

    check(exit != std::string::npos, "a history that holds no frame outputs the current color");
    check(exit < positionOf(frag, "gatherNeighborhood(texel, current);") && exit < positionOf(frag, "texelFetch(velocityImage")
          && exit < positionOf(frag, "sampleHistory(previousUv)"),
          "the early exit comes before any read of the history or depth");
    check(contains(frag, "for (int y = -1; y <= 1; ++y)") && contains(frag, "for (int x = -1; x <= 1; ++x)")
          && contains(frag, "texel + ivec2(x, y)") && contains(frag, "if (x == 0 && y == 0) { continue; }"),
          "the 3 x 3 neighborhood, the center taken before the loop");
    check(contains(frag, "vec3 sum = centerColor;") && contains(frag, "vec3 sumOfSquares = centerColor * centerColor;")
          && contains(frag, "const vec3 mean = sum / 9.0;")
          && contains(frag, "const vec3 sigma = sqrt(max(sumOfSquares / 9.0 - mean * mean, vec3(0.0)));"),
          "the mean and deviation over the nine colors");
    check(contains(frag, "around.closestDepth < 1.0 ? texelFetch(velocityImage, around.closestTexel, 0).xy : skyVelocity(uv, "
                         "pc.clipToPreviousDirection, pc.worldWRow)"), "the closest surface's motion, else the sky's");
    check(contains(frag, "const vec2 previousUv = uv - velocity;"),
          "the history is where the pixel was: uv minus velocity");
    check(contains(frag, "sampleHistory(previousUv)") && contains(frag, "clipToNeighborhood(rgbToYCoCg("),
          "the history is sampled at the previous uv and clipped in YCoCg");
    check(contains(frag, "mix(clippedHistory, current, temporalCurrentShare(current, clippedHistory, "
                         "pc.currentWeight, scale))"), "the result mixes the history to the current by the share");
    check(contains(frag, "pc.automaticExposure != 0u ? exposure.scale : pc.exposureScale"),
          "the exposure is the buffer's in automatic mode, the push's in manual");
  }

  // The field names of the first block `head { ... }`, in order, whatever their type
  std::vector<std::string> blockFields(const std::string& text,
                                       const std::string& head)
  {
    std::smatch block;

    if (!std::regex_search(text, block, std::regex(head + "\\s*\\{([^}]*)\\}")))
    {
      return {};
    }

    const std::string body = block[1].str();
    const std::regex field("\\b(?:float|uint|int|mat4|vec4)\\s+(\\w+)\\s*;");
    std::vector<std::string> names;

    for (std::sregex_iterator it(body.begin(), body.end(), field), end; it != end; ++it)
    {
      names.push_back((*it)[1].str());
    }

    return names;
  }

  void testShaderBlocks()
  {
    const std::string frag = readFile(VKE_TEMPORAL_RESOLVE_FRAG);

    check(!frag.empty(), "TemporalResolve.frag is readable");
    check((blockFields(frag, R"(layout\(push_constant\)\s+uniform\s+\w+)")
           == std::vector<std::string> { "clipToPreviousDirection", "worldWRow", "currentWeight", "historyValid",
                                         "automaticExposure", "exposureScale" }),
          "the push block's fields, in the order of TemporalResolvePush");
    check(offsetof(TemporalResolvePush, clipToPreviousDirection) == 0 && offsetof(TemporalResolvePush, worldWRow) == 64
          && offsetof(TemporalResolvePush, currentWeight) == 80 && offsetof(TemporalResolvePush, historyValid) == 84
          && offsetof(TemporalResolvePush, automaticExposure) == 88
          && offsetof(TemporalResolvePush, exposureScale) == 92 && sizeof(TemporalResolvePush) <= 128,
          "the push block's offsets, within the guaranteed 128 bytes");
  }

  void testShaderSets()
  {
    const std::string frag = readFile(VKE_TEMPORAL_RESOLVE_FRAG);

    check(contains(frag, "set = 0, binding = 0) uniform sampler2D currentImage")
          && contains(frag, "set = 1, binding = 0) uniform sampler2D historyImage")
          && contains(frag, "set = 2, binding = 0) uniform sampler2D velocityImage")
          && contains(frag, "set = 2, binding = 1) uniform sampler2D depthImage")
          && contains(frag, "set = 3, binding = 2) readonly buffer Exposure"),
          "the resolve reads the chain's image, the history, the velocity set and the exposure set");
  }

} // namespace

int main()
{
  testHaltonSequence();
  testJitterProjection();
  testHistory();
  testYCoCg();
  testNeighborhoodAndClip();
  testKnownNeighborhood();
  testCatmullRom();
  testBlend();
  testBlendExposure();
  testSanitize();
  testSkyReprojection();
  testSettings();
  testShaderConstants();
  testShaderFunctions();
  testShaderBlend();
  testShaderHistoryTaps();
  testShaderHistoryWeights();
  testShaderResolveFlow();
  testShaderBlocks();
  testShaderSets();

  if (g_failures == 0)
  {
    std::cout << "temporal: " << g_checks << " checks passed\n";
    return 0;
  }

  std::cout << "temporal: " << g_failures << " of " << g_checks << " checks failed\n";
  return 1;
}
