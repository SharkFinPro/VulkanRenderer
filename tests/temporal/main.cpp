// Headless checks of temporal anti-aliasing: the jitter sequence and its projection offset, the history's bookkeeping,
// the resolve's math (Temporal.h, mirrored by shaders/post/Temporal.glsl), the settings rules, and the shader constants
// and push block the C++ side mirrors. No engine, no GPU: ctest runs this.
#include "components/renderingManager/PostProcess.h"
#include "components/renderingManager/Temporal.h"
#include <glm/gtc/matrix_transform.hpp>
#include <glm/matrix.hpp>
#include <algorithm>
#include <array>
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
    check(first.jitter == jitterForPhase(0) && second.jitter == jitterForPhase(1), "the frame carries its phase's jitter");

    for (uint32_t i = 3; i < 2 * s_jitterPhaseCount + 1; ++i)
    {
      static_cast<void>(history.advance());
    }

    const TemporalFrame wrapped = history.advance();

    check(wrapped.phase == (2 * s_jitterPhaseCount + 1) % s_jitterPhaseCount, "the phase cycles through the sequence");

    history.restart();

    const TemporalFrame restarted = history.advance();

    check(!restarted.historyValid && restarted.phase == 0, "a restart makes the history invalid and starts the jitter over");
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
    check(nearly(rgbToYCoCg(glm::vec3(1.0f, 0.0f, 0.0f)), glm::vec3(0.25f, 0.5f, -0.25f)), "the red is Y 1/4, Co 1/2, Cg -1/4");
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
  }

  void testBlend()
  {
    const glm::vec3 grey(0.5f);
    const glm::vec3 history(0.2f);

    check(nearly(temporalCurrentShare(grey, grey, 0.1f), 0.1f), "equal colors share by the weight alone");
    check(nearly(temporalBlend(grey, grey, 0.1f), grey), "blending a color with itself is that color");
    check(temporalCurrentShare(glm::vec3(50.0f), history, 0.1f) < temporalCurrentShare(history, history, 0.1f),
          "a bright current color weighs less, against flicker");
    check(temporalCurrentShare(grey, glm::vec3(50.0f), 0.1f) > 0.1f, "a bright history weighs less too");

    bool inRange = true;

    for (const float weight : { s_minTaaCurrentWeight, 0.1f, s_maxTaaCurrentWeight })
    {
      const float share = temporalCurrentShare(grey, history, weight);
      inRange = inRange && share > 0.0f && share < 1.0f;
    }

    check(inRange, "the share stays inside (0, 1) for the valid weights");
    check(temporalCurrentShare(glm::vec3(0.0f), glm::vec3(0.0f), 0.1f) == 0.1f, "black blends by the weight");

    const float nan = std::numeric_limits<float>::quiet_NaN();
    const float inf = std::numeric_limits<float>::infinity();
    const glm::vec3 cleaned = sanitizeTemporal(glm::vec3(nan, inf, -3.0f));

    check(cleaned.x == 0.0f && cleaned.y == s_temporalMaxValue && cleaned.z == 0.0f,
          "NaN and negative values become 0 and infinity the cap");

    const glm::vec3 blended = temporalBlend(sanitizeTemporal(glm::vec3(inf)), sanitizeTemporal(glm::vec3(nan)), 0.1f);

    check(std::isfinite(blended.x) && blended.x <= s_temporalMaxValue, "a sanitized blend is finite");
  }

  // Poses to compare the one matrix product against cameraVelocity at
  struct Pose {
    glm::vec3 eye;
    glm::vec3 target;
  };

  void testReprojection()
  {
    const std::array<Pose, 3> previousPoses { Pose { { 0.0f, 0.0f, 0.0f }, { 0.0f, 0.0f, -1.0f } },
                                              Pose { { 3.0f, 1.0f, 2.0f }, { 0.0f, 0.0f, -5.0f } },
                                              Pose { { -4.0f, 2.0f, 8.0f }, { 1.0f, 0.0f, 0.0f } } };
    const std::array<Pose, 3> currentPoses { Pose { { 0.5f, 0.0f, 0.0f }, { 0.5f, 0.0f, -1.0f } },
                                             Pose { { 3.0f, 1.0f, 2.0f }, { 1.0f, 1.0f, -5.0f } },
                                             Pose { { -3.0f, 2.0f, 8.0f }, { 1.5f, 0.0f, 0.0f } } };

    bool matches = true;

    for (std::size_t i = 0; i < previousPoses.size(); ++i)
    {
      const glm::mat4 previous = projection() * glm::lookAt(previousPoses[i].eye, previousPoses[i].target, glm::vec3(0, 1, 0));
      const glm::mat4 current = projection() * glm::lookAt(currentPoses[i].eye, currentPoses[i].target, glm::vec3(0, 1, 0));
      const TemporalResolvePush push = makeTemporalResolvePush(current, previous, 0.1f, true);

      for (const glm::vec2& uv : { glm::vec2(0.5f), glm::vec2(0.1f, 0.8f), glm::vec2(0.9f, 0.2f) })
      {
        for (const float depth : { 0.5f, 0.99f, 1.0f })
        {
          matches = matches
            && nearly(reprojectedVelocity(uv, depth, push.clipToPreviousClip, push.worldWRow),
                      cameraVelocity(uv, depth, glm::inverse(current), previous), 1e-3f);
        }
      }
    }

    check(matches, "the reprojection matrix gives the velocity cameraVelocity gives");

    const glm::mat4 still = projection() * glm::lookAt(glm::vec3(1.0f, 2.0f, 3.0f), glm::vec3(0.0f), glm::vec3(0, 1, 0));
    const TemporalResolvePush push = makeTemporalResolvePush(still, still, 0.25f, false);

    check(nearly(reprojectedVelocity(glm::vec2(0.3f, 0.6f), 1.0f, push.clipToPreviousClip, push.worldWRow), glm::vec2(0.0f), 1e-4f),
          "a still camera has no motion at depth 1");
    check(push.currentWeight == 0.25f && push.historyValid == 0, "the push carries the weight and the validity");
    check(makeTemporalResolvePush(still, still, 0.25f, true).historyValid == 1, "a valid history is flagged 1");

    const TemporalResolvePush singular = makeTemporalResolvePush(glm::mat4(0.0f), still, 0.1f, true);

    check(reprojectedVelocity(glm::vec2(0.5f), 0.5f, singular.clipToPreviousClip, singular.worldWRow) == glm::vec2(0.0f),
          "a matrix that cannot be inverted gives no motion");
  }

  void testSettings()
  {
    PostProcessSettings settings;

    check(!settings.taa.enabled && settings.taa.currentWeight == 0.1f && isValidPostProcessSettings(settings),
          "TAA is off by default, with a weight of 0.1");
    check(!taaActive(settings.taa) && !velocityWanted(settings), "a view without TAA wants no velocity");

    settings.taa.enabled = true;

    check(taaActive(settings.taa) && velocityWanted(settings), "TAA is active and wants velocity");

    settings.taa.enabled = false;
    settings.debugView = PostDebugView::velocity;

    check(velocityWanted(settings), "the velocity debug view still wants velocity");

    const float nan = std::numeric_limits<float>::quiet_NaN();
    const float inf = std::numeric_limits<float>::infinity();
    const std::array<float, 8> weights { s_minTaaCurrentWeight, 0.1f, s_maxTaaCurrentWeight, 0.01f, 0.51f, nan, inf, -0.1f };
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

  bool contains(const std::string& text,
                const char* part)
  {
    return text.find(part) != std::string::npos;
  }

  void testShaderConstants()
  {
    const std::string glsl = readFile(VKE_TEMPORAL_GLSL);

    check(!glsl.empty(), "Temporal.glsl is readable");
    check(defineEquals(glsl, "TEMPORAL_MAX_VALUE", s_temporalMaxValue), "TEMPORAL_MAX_VALUE");
    check(defineEquals(glsl, "TEMPORAL_EPSILON", s_temporalEpsilon), "TEMPORAL_EPSILON");
    check(defineEquals(glsl, "TEMPORAL_CLIP_SIGMA", s_temporalClipSigma), "TEMPORAL_CLIP_SIGMA");

    check(contains(glsl, "0.25 * rgb.r + 0.5 * rgb.g + 0.25 * rgb.b") && contains(glsl, "0.5 * rgb.r - 0.5 * rgb.b")
          && contains(glsl, "-0.25 * rgb.r + 0.5 * rgb.g - 0.25 * rgb.b"), "the YCoCg transform");
    check(contains(glsl, "vec3(ycc.x + ycc.y - ycc.z, ycc.x + ycc.z, ycc.x - ycc.y - ycc.z)"), "the inverse YCoCg transform");
    check(contains(glsl, "f * (-0.5 + f * (1.0 - 0.5 * f))") && contains(glsl, "1.0 + f * f * (-2.5 + 1.5 * f)")
          && contains(glsl, "f * (0.5 + f * (2.0 - 1.5 * f))") && contains(glsl, "f * f * (-0.5 + 0.5 * f)"),
          "the Catmull-Rom weights");
    check(contains(glsl, "1.0 / (1.0 + luma)"), "the luma weight");
    check(contains(glsl, "float largest = max(scaled.x, max(scaled.y, scaled.z));")
          && contains(glsl, "largest > 1.0 ? mean + offset / largest : history"), "the clip to the box");
    check(contains(glsl, "clipToPreviousClip * clip / worldW") && contains(glsl, "dot(worldWRow, clip)"),
          "the reprojected velocity");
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
           == std::vector<std::string> { "clipToPreviousClip", "worldWRow", "currentWeight", "historyValid" }),
          "the push block's fields, in the order of TemporalResolvePush");
    check(offsetof(TemporalResolvePush, clipToPreviousClip) == 0 && offsetof(TemporalResolvePush, worldWRow) == 64
          && offsetof(TemporalResolvePush, currentWeight) == 80 && offsetof(TemporalResolvePush, historyValid) == 84
          && sizeof(TemporalResolvePush) <= 128, "the push block's offsets, within the guaranteed 128 bytes");
    check(contains(frag, "set = 0, binding = 0) uniform sampler2D currentImage")
          && contains(frag, "set = 1, binding = 0) uniform sampler2D historyImage")
          && contains(frag, "set = 2, binding = 0) uniform sampler2D velocityImage")
          && contains(frag, "set = 2, binding = 1) uniform sampler2D depthImage"),
          "the resolve reads the chain's image, the history and the velocity set");
    check(contains(frag, "closestDepth < 1.0") && contains(frag, "reprojectedVelocity(uv, 1.0,"),
          "a neighborhood with no opaque surface uses the camera's motion");
  }

} // namespace

int main()
{
  testHaltonSequence();
  testJitterProjection();
  testHistory();
  testYCoCg();
  testNeighborhoodAndClip();
  testCatmullRom();
  testBlend();
  testReprojection();
  testSettings();
  testShaderConstants();
  testShaderBlocks();

  if (g_failures == 0)
  {
    std::cout << "temporal: " << g_checks << " checks passed\n";
    return 0;
  }

  std::cout << "temporal: " << g_failures << " of " << g_checks << " checks failed\n";
  return 1;
}
