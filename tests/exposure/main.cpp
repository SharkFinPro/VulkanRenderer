// Headless checks of the exposure and tonemapping math, the post process settings rules, and the shader constants they
// mirror. No engine, no GPU: ctest runs this.
#include "components/renderingManager/Exposure.h"
#include "components/renderingManager/PostProcess.h"
#include <array>
#include <cmath>
#include <cstdint>
#include <fstream>
#include <iostream>
#include <limits>
#include <regex>
#include <sstream>
#include <string>

namespace {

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
              const float tolerance = 1e-4f)
  {
    return std::fabs(a - b) <= tolerance;
  }

  using namespace vke;

  void testScale()
  {
    check(exposureScale(0.0f) == 1.0f, "0 EV scales by exactly 1");
    check(exposureScale(1.0f) == 2.0f, "1 EV doubles");
    check(nearly(exposureScale(-2.0f), 0.25f), "-2 EV quarters");
  }

  void testLuminanceBin()
  {
    const float nan = std::numeric_limits<float>::quiet_NaN();
    const float inf = std::numeric_limits<float>::infinity();

    struct Case {
      float luminance;
      uint32_t bin;
      const char* name;
    };

    const std::array cases {
      Case { 0.0f, 0, "zero is bin 0" },
      Case { -1.0f, 0, "negative is bin 0" },
      Case { nan, 0, "NaN is bin 0" },
      Case { std::exp2(-13.0f), 0, "below the range is bin 0" },
      Case { std::exp2(-12.0f), 1, "the bottom of the range is bin 1" },
      Case { std::exp2(12.0f), 255, "the top of the range is bin 255" },
      Case { std::exp2(20.0f), 255, "above the range is bin 255" },
      Case { inf, 255, "infinity is bin 255" },
    };

    for (const Case& c : cases)
    {
      check(luminanceBin(c.luminance) == c.bin, c.name);
    }

    bool monotonic = true;
    uint32_t previous = 0;

    for (float logLuminance = -14.0f; logLuminance <= 14.0f; logLuminance += 0.05f)
    {
      const uint32_t bin = luminanceBin(std::exp2(logLuminance));

      monotonic = monotonic && bin >= previous && bin < s_exposureHistogramBins;
      previous = bin;
    }

    check(monotonic, "bins grow with luminance and stay in range");
    check(luminanceBin(0.18f) > 1 && luminanceBin(0.18f) < 255, "middle grey is inside the range");
  }

  void testHistogramAverage()
  {
    std::array<uint32_t, s_exposureHistogramBins> bins {};

    bins[100] = 50;
    check(nearly(histogramAverageLogLuminance(bins, 50), binCenterLogLuminance(100)), "one bin averages to its center");

    bins[0] = 30;
    check(nearly(histogramAverageLogLuminance(bins, 80), binCenterLogLuminance(100)), "bin 0 is ignored");

    bins[0] = 50;
    bins[100] = 0;
    check(histogramAverageLogLuminance(bins, 50) == s_minLogLuminance, "only bin 0 gives the range minimum");

    bins[0] = 0;
    bins[100] = 10;
    bins[200] = 10;
    const float mean = histogramAverageLogLuminance(bins, 20);
    check(nearly(mean, 0.5f * (binCenterLogLuminance(100) + binCenterLogLuminance(200))), "two bins average evenly");

    check(binCenterLogLuminance(1) > s_minLogLuminance && binCenterLogLuminance(255) < s_maxLogLuminance,
          "bin centers are inside the range");
  }

  void testAdaptation()
  {
    check(adaptLogLuminance(1.0f, 5.0f, 0.0f, 3.0f, 1.0f) == 1.0f, "no time leaves the value");
    check(adaptLogLuminance(1.0f, 5.0f, -1.0f, 3.0f, 1.0f) == 1.0f, "negative time leaves the value");
    check(nearly(adaptLogLuminance(1.0f, 5.0f, 1000.0f, 3.0f, 1.0f), 5.0f), "a long time reaches the target");
    check(nearly(adaptLogLuminance(1.0f, 5.0f, 0.1f, 3.0f, 1.0f), 1.0f + 4.0f * (1.0f - std::exp(-0.3f))),
          "brightening uses the brighten speed");
    check(nearly(adaptLogLuminance(5.0f, 1.0f, 0.1f, 3.0f, 1.0f), 5.0f - 4.0f * (1.0f - std::exp(-0.1f))),
          "darkening uses the darken speed");
    check(adaptLogLuminance(1.0f, 5.0f, 0.1f, 0.0f, 1.0f) == 1.0f, "a zero speed holds");

    bool never = true;

    for (float dt = 0.001f; dt < 50.0f; dt *= 1.7f)
    {
      const float up = adaptLogLuminance(0.0f, 4.0f, dt, 3.0f, 1.0f);
      const float down = adaptLogLuminance(4.0f, 0.0f, dt, 3.0f, 1.0f);

      never = never && up >= 0.0f && up <= 4.0f && down >= 0.0f && down <= 4.0f;
    }

    check(never, "adaptation never overshoots");
  }

  void testAutomaticExposure()
  {
    ExposureSettings settings;
    settings.mode = ExposureMode::automatic;

    const float grey = std::log2(s_middleGrey);

    check(nearly(automaticExposureEv(grey, settings), 0.0f), "middle grey needs no exposure");

    settings.exposureEv = 1.5f;
    check(nearly(automaticExposureEv(grey, settings), 1.5f), "compensation is added");

    settings.exposureEv = 0.0f;
    check(nearly(automaticExposureEv(grey + 1.0f, settings), -1.0f), "a brighter scene is darkened");
    check(automaticExposureEv(-100.0f, settings) == settings.maxEv, "the exposure is capped at maxEv");
    check(automaticExposureEv(100.0f, settings) == settings.minEv, "the exposure is floored at minEv");

    settings.minEv = -1.0f;
    settings.maxEv = 2.0f;
    check(automaticExposureEv(-100.0f, settings) == 2.0f && automaticExposureEv(100.0f, settings) == -1.0f,
          "custom limits apply");
  }

  void testClampOperator()
  {
    const Rgb inside = tonemap(TonemapOperator::clamp, { 0.25f, 0.5f, 1.0f });
    check(inside[0] == 0.25f && inside[1] == 0.5f && inside[2] == 1.0f, "clamp keeps colors in range");

    const Rgb outside = tonemap(TonemapOperator::clamp, { -1.0f, 2.0f, 0.0f });
    check(outside[0] == 0.0f && outside[1] == 1.0f && outside[2] == 0.0f, "clamp cuts colors outside the range");
  }

  void testReinhard()
  {
    check(tonemap(TonemapOperator::reinhard, { 1.0f, 1.0f, 1.0f })[0] == 0.5f, "reinhard of 1 is 0.5");
    check(tonemap(TonemapOperator::reinhard, { 0.0f, 0.0f, 0.0f })[1] == 0.0f, "reinhard of 0 is 0");
    check(tonemap(TonemapOperator::reinhard, { 1e30f, 0.0f, 0.0f })[0] <= 1.0f, "reinhard stays at most 1");
    check(tonemap(TonemapOperator::reinhard, { std::numeric_limits<float>::infinity(), -1.0f, 0.0f })[0] <= 1.0f,
          "reinhard of infinity stays at most 1");
    check(tonemap(TonemapOperator::reinhard, { -1.0f, 0.0f, 0.0f })[0] == 0.0f, "reinhard of a negative is 0");
  }

  // Each operator maps grey ramps up in luminance and never past 1
  void testMonotonicAndBounded(const TonemapOperator op,
                               const char* name)
  {
    bool monotonic = true;
    bool bounded = true;
    float previous = 0.0f;

    for (float x = 0.0f; x < 100.0f; x += x < 1.0f ? 0.01f : 0.5f)
    {
      const float mapped = tonemap(op, { x, x, x })[0];

      monotonic = monotonic && mapped >= previous - 1e-6f;
      bounded = bounded && mapped >= 0.0f && mapped <= 1.0f;
      previous = mapped;
    }

    check(monotonic, name);
    check(bounded, name);
  }

  void testAcesAndNeutral()
  {
    check(tonemap(TonemapOperator::acesFitted, { 0.0f, 0.0f, 0.0f })[0] == 0.0f, "aces of 0 is 0");
    testMonotonicAndBounded(TonemapOperator::acesFitted, "aces is monotonic and within [0, 1]");
    testMonotonicAndBounded(TonemapOperator::khronosPbrNeutral, "neutral is monotonic and within [0, 1]");
    testMonotonicAndBounded(TonemapOperator::reinhard, "reinhard is monotonic and within [0, 1]");

    // Below the compression start the neutral operator only subtracts its offset: x - 6.25 x^2 under 0.08, else 0.04
    check(nearly(tonemap(TonemapOperator::khronosPbrNeutral, { 0.5f, 0.5f, 0.5f })[0], 0.46f, 1e-6f),
          "neutral subtracts 0.04 below the compression start");
    check(nearly(tonemap(TonemapOperator::khronosPbrNeutral, { 0.04f, 0.04f, 0.04f })[0], 6.25f * 0.0016f, 1e-6f),
          "neutral subtracts its quadratic toe for dark colors");
    check(tonemap(TonemapOperator::khronosPbrNeutral, { 0.0f, 0.0f, 0.0f })[0] == 0.0f, "neutral of black is black");

    const Rgb bright = tonemap(TonemapOperator::khronosPbrNeutral, { 50.0f, 50.0f, 50.0f });
    check(bright[0] <= 1.0f && bright[0] > 0.9f, "neutral compresses highlights below 1");
    check(bright[0] == bright[1] && bright[1] == bright[2], "neutral keeps grey grey");
  }

  void testSettings()
  {
    const float nan = std::numeric_limits<float>::quiet_NaN();

    check(isValidPostProcessSettings({}), "the defaults are valid");

    PostProcessSettings s;
    s.exposure.exposureEv = nan;
    check(!isValidPostProcessSettings(s), "NaN exposure is rejected");

    s = {};
    s.exposure.maxEv = std::numeric_limits<float>::infinity();
    check(!isValidPostProcessSettings(s), "infinite limit is rejected");

    s = {};
    s.exposure.minEv = 5.0f;
    s.exposure.maxEv = -5.0f;
    check(!isValidPostProcessSettings(s), "min above max is rejected");

    s.exposure.minEv = 2.0f;
    s.exposure.maxEv = 2.0f;
    check(isValidPostProcessSettings(s), "equal limits are valid");

    s = {};
    s.exposure.darkenSpeed = -1.0f;
    check(!isValidPostProcessSettings(s), "a negative speed is rejected");

    s = {};
    s.exposure.brightenSpeed = 0.0f;
    check(isValidPostProcessSettings(s), "a zero speed is valid");

    s = {};
    s.tonemap = static_cast<TonemapOperator>(4);
    check(!isValidPostProcessSettings(s), "an unknown operator is rejected");

    s = {};
    s.exposure.mode = static_cast<ExposureMode>(2);
    check(!isValidPostProcessSettings(s), "an unknown exposure mode is rejected");

    check(PostProcessSettings {}.tonemap == TonemapOperator::clamp
          && PostProcessSettings {}.exposure.mode == ExposureMode::manual
          && PostProcessSettings {}.exposure.exposureEv == 0.0f,
          "the defaults clamp at 0 EV, manual");
  }

  std::string readFile(const char* path)
  {
    std::ifstream file(path);
    std::stringstream buffer;
    buffer << file.rdbuf();

    return buffer.str();
  }

  // The value of `#define name value`, without a trailing u; empty when it is not defined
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

    return !found.empty() && std::fabs(std::stof(found) - value) < 1e-6f;
  }

  void testExposureGlsl(const std::string& glsl)
  {
    check(!glsl.empty(), "Exposure.glsl is readable");
    check(defineEquals(glsl, "EXPOSURE_HISTOGRAM_BINS", static_cast<float>(s_exposureHistogramBins)),
          "EXPOSURE_HISTOGRAM_BINS");
    check(defineEquals(glsl, "EXPOSURE_MIN_LOG_LUMINANCE", s_minLogLuminance), "EXPOSURE_MIN_LOG_LUMINANCE");
    check(defineEquals(glsl, "EXPOSURE_MAX_LOG_LUMINANCE", s_maxLogLuminance), "EXPOSURE_MAX_LOG_LUMINANCE");
    check(defineEquals(glsl, "EXPOSURE_MIDDLE_GREY", s_middleGrey), "EXPOSURE_MIDDLE_GREY");
  }

  void testTonemapGlsl(const std::string& glsl)
  {
    check(!glsl.empty(), "Tonemap.glsl is readable");
    check(defineEquals(glsl, "TONEMAP_CLAMP", static_cast<float>(TonemapOperator::clamp)), "TONEMAP_CLAMP");
    check(defineEquals(glsl, "TONEMAP_REINHARD", static_cast<float>(TonemapOperator::reinhard)), "TONEMAP_REINHARD");
    check(defineEquals(glsl, "TONEMAP_ACES_FITTED", static_cast<float>(TonemapOperator::acesFitted)),
          "TONEMAP_ACES_FITTED");
    check(defineEquals(glsl, "TONEMAP_KHRONOS_PBR_NEUTRAL", static_cast<float>(TonemapOperator::khronosPbrNeutral)),
          "TONEMAP_KHRONOS_PBR_NEUTRAL");
    check(defineEquals(glsl, "TONEMAP_MAX_INPUT", s_maxTonemapInput), "TONEMAP_MAX_INPUT");
    check(defineEquals(glsl, "NEUTRAL_START_COMPRESSION", s_neutralStartCompression), "NEUTRAL_START_COMPRESSION");
    check(defineEquals(glsl, "NEUTRAL_DESATURATION", s_neutralDesaturation), "NEUTRAL_DESATURATION");
  }

} // namespace

int main()
{
  testScale();
  testLuminanceBin();
  testHistogramAverage();
  testAdaptation();
  testAutomaticExposure();
  testClampOperator();
  testReinhard();
  testAcesAndNeutral();
  testSettings();
  testExposureGlsl(readFile(VKE_EXPOSURE_GLSL));
  testTonemapGlsl(readFile(VKE_TONEMAP_GLSL));

  std::cout << g_checks << " checks, " << g_failures << " failures\n";

  return g_failures == 0 ? 0 : 1;
}
