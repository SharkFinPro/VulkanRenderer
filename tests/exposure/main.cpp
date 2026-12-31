// Headless checks of the exposure and tonemapping math, the post process settings rules, and the shader constants they
// mirror. No engine, no GPU: ctest runs this.
#include "components/renderingManager/Exposure.h"
#include "components/renderingManager/PostProcess.h"
#include "utilities/LightingSpace.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <fstream>
#include <iostream>
#include <limits>
#include <regex>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

// Just enough of GLSL to run Tonemap.glsl's tonemapToDisplay, extracted by CMake
namespace glsl {

  using uint = uint32_t;

  struct bvec3 {
    bool r, g, b;
  };

  struct vec3 {
    float r, g, b;

    explicit vec3(const double v) : r(static_cast<float>(v)), g(r), b(r) {}
    vec3(const float r, const float g, const float b) : r(r), g(g), b(b) {}
  };

  struct vec4 {
    vec3 rgb;
    float a;

    vec4(const vec3 rgb, const double a) : rgb(rgb), a(static_cast<float>(a)) {}
  };

  bvec3 isnan(const vec3 v)
  {
    return { std::isnan(v.r), std::isnan(v.g), std::isnan(v.b) };
  }

  vec3 mix(const vec3 x, const vec3 y, const bvec3 take)
  {
    return { take.r ? y.r : x.r, take.g ? y.g : x.g, take.b ? y.b : x.b };
  }

  vec3 tonemap(const uint op, const vec3 color)
  {
    const vke::Rgb mapped = vke::tonemap(static_cast<vke::TonemapOperator>(op), { color.r, color.g, color.b });

    return { mapped[0], mapped[1], mapped[2] };
  }

  // shaders/common/SceneColor.glsl's, with its specialization constant as a variable
  bool lightsInLinearSpace = false;

  vec3 displayColor(const vec3 color)
  {
    if (!lightsInLinearSpace)
    {
      return color;
    }

    return { vke::srgbFromLinear(color.r), vke::srgbFromLinear(color.g), vke::srgbFromLinear(color.b) };
  }

#include "TonemapToDisplay.inl"

} // namespace glsl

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

  // The center of every bin but 0 lands in that bin
  void testBinRoundTrip()
  {
    bool roundTrips = true;

    for (uint32_t bin = 1; bin < s_exposureHistogramBins; ++bin)
    {
      roundTrips = roundTrips && luminanceBin(std::exp2(binCenterLogLuminance(bin))) == bin;
    }

    check(roundTrips, "luminanceBin(exp2(binCenterLogLuminance(b))) == b for b in 1..255");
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

  // Each EV field beyond +-64 is rejected, the others valid
  void testEvBounds(const float ev)
  {
    PostProcessSettings s;
    s.exposure.exposureEv = ev;
    check(!isValidPostProcessSettings(s), "an exposure EV beyond +-64 is rejected");

    s = {};
    s.exposure.minEv = ev;
    s.exposure.maxEv = std::max(ev, 0.0f);
    check(!isValidPostProcessSettings(s), "a min EV beyond +-64 is rejected");

    s = {};
    s.exposure.minEv = std::min(ev, 0.0f);
    s.exposure.maxEv = ev;
    check(!isValidPostProcessSettings(s), "a max EV beyond +-64 is rejected");
  }

  // The fitted ACES curve at 1: (1 * (2.51 + 0.03)) / (1 * (2.43 + 0.59) + 0.14) = 2.54 / 3.16
  void testAcesGolden()
  {
    const float expected = 2.54f / 3.16f;

    check(nearly(tonemap(TonemapOperator::acesFitted, { 1.0f, 1.0f, 1.0f })[0], expected, 1e-5f),
          "aces of 1 is 2.54 / 3.16");
  }

  // Khronos PBR Neutral of grey (1, 1, 1): the lowest channel 1 is not under 0.08, so the offset is 0.04 and the
  // color 0.96. The peak 0.96 is past the start 0.76, d = 1 - 0.76 = 0.24 and
  // newPeak = 1 - 0.24^2 / (0.96 + 0.24 - 0.76) = 1 - 0.0576 / 0.44 = 1 - 0.130909... = 0.869090909. Grey scales to
  // the new peak (newPeak / peak * 0.96) and the desaturation blends toward the new peak, which is already there.
  void testNeutralGreyGolden()
  {
    const Rgb grey = tonemap(TonemapOperator::khronosPbrNeutral, { 1.0f, 1.0f, 1.0f });

    check(nearly(grey[0], 0.869090909f, 1e-5f) && nearly(grey[1], 0.869090909f, 1e-5f)
          && nearly(grey[2], 0.869090909f, 1e-5f), "neutral of grey 1 is 0.869091");
  }

  // Khronos PBR Neutral of (2.0, 0.5, 0.1), step by step:
  //   lowest = 0.1, not under 0.08, so offset = 0.04 and the color is (1.96, 0.46, 0.06)
  //   peak = 1.96, past the start 0.76; d = 0.24
  //   newPeak = 1 - 0.0576 / (1.96 + 0.24 - 0.76) = 1 - 0.0576 / 1.44 = 1 - 0.04 = 0.96
  //   the color scales by newPeak / peak = 0.96 / 1.96 = 0.489796: (0.96, 0.225306, 0.029388)
  //   g = 1 - 1 / (0.15 * (1.96 - 0.96) + 1) = 1 - 1 / 1.15 = 0.130435
  //   each channel moves toward newPeak by g: scaled + (0.96 - scaled) * g
  //     r = 0.96 + 0 = 0.96
  //     g = 0.225306 + 0.734694 * 0.130435 = 0.225306 + 0.095830 = 0.321136
  //     b = 0.029388 + 0.930612 * 0.130435 = 0.029388 + 0.121384 = 0.150772
  void testNeutralSaturatedGolden()
  {
    const Rgb color = tonemap(TonemapOperator::khronosPbrNeutral, { 2.0f, 0.5f, 0.1f });

    check(nearly(color[0], 0.96f, 1e-5f), "neutral of (2, 0.5, 0.1) red is 0.96");
    check(nearly(color[1], 0.321136f, 1e-5f), "neutral of (2, 0.5, 0.1) green is 0.321136");
    check(nearly(color[2], 0.150772f, 1e-5f), "neutral of (2, 0.5, 0.1) blue is 0.150772");
  }

  void testSampleCount()
  {
    check(histogramSampleCount(1920, 1080) == 960u * 540u, "even extents sample half the texels per axis");
    check(histogramSampleCount(1921, 1081) == 961u * 541u, "odd extents round up");
    check(histogramSampleCount(1, 1) == 1u, "a one texel image samples its texel");
    check(histogramSampleCount(0, 5) == 0u, "an empty image samples nothing");
  }

  void testEvLimits()
  {
    PostProcessSettings s;
    s.exposure.exposureEv = s_maxExposureEv;
    s.exposure.minEv = -s_maxExposureEv;
    s.exposure.maxEv = s_maxExposureEv;
    check(isValidPostProcessSettings(s), "EVs of exactly +-64 are valid");

    testEvBounds(65.0f);
    testEvBounds(-65.0f);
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
          && PostProcessSettings {}.exposure.exposureEv == 0.0f && PostProcessSettings {}.dither,
          "the defaults clamp at 0 EV, manual, and dither");
  }

  // The display image is drawn alpha blended into the UI, so no scene alpha may reach it
  void testDisplayIsOpaque()
  {
    const float nan = std::numeric_limits<float>::quiet_NaN();
    bool opaque = true;

    for (const auto op : { TonemapOperator::clamp, TonemapOperator::reinhard, TonemapOperator::acesFitted,
                           TonemapOperator::khronosPbrNeutral })
    {
      for (const float alpha : { 0.0f, 0.5f, 1.0f, nan })
      {
        const glsl::vec4 scene({ 0.25f, 0.5f, 0.75f }, alpha);

        opaque = opaque && glsl::tonemapToDisplay(static_cast<uint32_t>(op), scene).a == 1.0f;
      }
    }

    check(opaque, "a scene alpha of 0, 0.5, 1 or NaN gives a display alpha of 1");

    const glsl::vec4 scene({ nan, 0.5f, 2.0f }, 0.0);
    const glsl::vec4 display = glsl::tonemapToDisplay(static_cast<uint32_t>(TonemapOperator::clamp), scene);

    check(display.rgb.r == 0.0f && display.rgb.g == 0.5f && display.rgb.b == 1.0f,
          "the display mapping stores NaN as 0 and clamps the color");
  }

  // In the linear lighting space, clamp of a decoded color encodes back to itself
  void testDisplayEncodes()
  {
    glsl::lightsInLinearSpace = true;
    bool exact = true;

    for (int i = 0; i < 256; ++i)
    {
      const float decoded = vke::linearFromSrgb(static_cast<float>(i) / 255.0f);
      const glsl::vec4 scene({ decoded, decoded, decoded }, 1.0);
      const glsl::vec4 display = glsl::tonemapToDisplay(static_cast<uint32_t>(TonemapOperator::clamp), scene);

      exact = exact && std::lround(display.rgb.r * 255.0f) == i;
    }

    glsl::lightsInLinearSpace = false;

    check(exact, "clamp of a decoded color encodes back to itself");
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

  void testHistogramGlsl(const std::string& glsl,
                         const std::string& histogram)
  {
    check(defineEquals(glsl, "EXPOSURE_HISTOGRAM_GROUP_SIZE", static_cast<float>(s_histogramGroupSize)),
          "EXPOSURE_HISTOGRAM_GROUP_SIZE");
    check(defineEquals(glsl, "EXPOSURE_HISTOGRAM_TEXELS_PER_THREAD", static_cast<float>(s_histogramTexelsPerThread)),
          "EXPOSURE_HISTOGRAM_TEXELS_PER_THREAD");
    check(defineEquals(glsl, "EXPOSURE_HISTOGRAM_SAMPLE_STRIDE", static_cast<float>(s_histogramSampleStride)),
          "EXPOSURE_HISTOGRAM_SAMPLE_STRIDE");
    check(glsl.find("EXPOSURE_HISTOGRAM_GROUP_SIZE * EXPOSURE_HISTOGRAM_TEXELS_PER_THREAD"
                    " * EXPOSURE_HISTOGRAM_SAMPLE_STRIDE") != std::string::npos,
          "the tile size is group size * texels per thread * stride");

    check(histogram.find("local_size_x = EXPOSURE_HISTOGRAM_GROUP_SIZE, local_size_y = EXPOSURE_HISTOGRAM_GROUP_SIZE")
          != std::string::npos, "the histogram pass runs one group size square workgroup");
    check(histogram.find("texel = tileOrigin + sampleIndex * EXPOSURE_HISTOGRAM_SAMPLE_STRIDE") != std::string::npos,
          "the histogram pass strides its samples");
  }

  void testLuminanceWeightsGlsl(const std::string& glsl)
  {
    check(defineEquals(glsl, "EXPOSURE_LUMINANCE_WEIGHT_R", s_luminanceWeights[0]), "EXPOSURE_LUMINANCE_WEIGHT_R");
    check(defineEquals(glsl, "EXPOSURE_LUMINANCE_WEIGHT_G", s_luminanceWeights[1]), "EXPOSURE_LUMINANCE_WEIGHT_G");
    check(defineEquals(glsl, "EXPOSURE_LUMINANCE_WEIGHT_B", s_luminanceWeights[2]), "EXPOSURE_LUMINANCE_WEIGHT_B");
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
  }

  void testAcesGlsl(const std::string& glsl)
  {
    check(defineEquals(glsl, "ACES_A", s_acesA), "ACES_A");
    check(defineEquals(glsl, "ACES_B", s_acesB), "ACES_B");
    check(defineEquals(glsl, "ACES_C", s_acesC), "ACES_C");
    check(defineEquals(glsl, "ACES_D", s_acesD), "ACES_D");
    check(defineEquals(glsl, "ACES_E", s_acesE), "ACES_E");
  }

  void testNeutralGlsl(const std::string& glsl)
  {
    check(defineEquals(glsl, "NEUTRAL_TOE_START", s_neutralToeStart), "NEUTRAL_TOE_START");
    check(defineEquals(glsl, "NEUTRAL_TOE_SCALE", s_neutralToeScale), "NEUTRAL_TOE_SCALE");
    check(defineEquals(glsl, "NEUTRAL_OFFSET", s_neutralOffset), "NEUTRAL_OFFSET");
    check(defineEquals(glsl, "NEUTRAL_START_COMPRESSION", s_neutralStartCompression), "NEUTRAL_START_COMPRESSION");
    check(defineEquals(glsl, "NEUTRAL_DESATURATION", s_neutralDesaturation), "NEUTRAL_DESATURATION");
  }

  // The scalar field names of the first block `head { ... }` in the text, in order; empty when there is none
  std::vector<std::string> blockFields(const std::string& text,
                                       const std::string& head)
  {
    std::smatch block;

    if (!std::regex_search(text, block, std::regex(head + "\\s*\\{([^}]*)\\}")))
    {
      return {};
    }

    const std::string body = block[1].str();
    const std::regex field("\\b(?:float|uint|int)\\s+(\\w+)\\s*;");
    std::vector<std::string> names;

    for (std::sregex_iterator it(body.begin(), body.end(), field), end; it != end; ++it)
    {
      names.push_back((*it)[1].str());
    }

    return names;
  }

  const std::string pushBlockHead = R"(layout\(push_constant\)\s+uniform\s+\w+)";
  const std::string exposureBlockHead = R"(buffer\s+Exposure)";

  // Every field is four bytes, so field i sits at offset 4 i in a push constant block and in std430
  void testFieldOrder(const std::vector<std::string>& found,
                      const std::vector<std::pair<std::string, size_t>>& expected,
                      const size_t structSize,
                      const char* name)
  {
    bool matches = found.size() == expected.size() && structSize == 4 * expected.size();

    for (size_t i = 0; matches && i < expected.size(); ++i)
    {
      matches = found[i] == expected[i].first && expected[i].second == 4 * i;
    }

    check(matches, name);
  }

  void testTonemapBlocks(const std::string& frag)
  {
    check(!frag.empty(), "Tonemap.frag is readable");

    testFieldOrder(blockFields(frag, pushBlockHead),
                   { { "tonemapOperator", offsetof(TonemapPush, tonemapOperator) },
                     { "automaticExposure", offsetof(TonemapPush, automaticExposure) },
                     { "exposureScale", offsetof(TonemapPush, exposureScale) },
                     { "dither", offsetof(TonemapPush, dither) } },
                   sizeof(TonemapPush), "Tonemap.frag's push block matches TonemapPush");

    testFieldOrder(blockFields(frag, exposureBlockHead),
                   { { "adaptedLogLuminance", offsetof(ExposureState, adaptedLogLuminance) },
                     { "scale", offsetof(ExposureState, scale) },
                     { "initialized", offsetof(ExposureState, initialized) } },
                   sizeof(ExposureState), "Tonemap.frag's exposure buffer matches ExposureState");
  }

  void testAverageBlocks(const std::string& comp)
  {
    check(!comp.empty(), "ExposureAverage.comp is readable");

    testFieldOrder(blockFields(comp, pushBlockHead),
                   { { "deltaSeconds", offsetof(ExposureAveragePush, deltaSeconds) },
                     { "pixelCount", offsetof(ExposureAveragePush, pixelCount) },
                     { "minEv", offsetof(ExposureAveragePush, minEv) },
                     { "maxEv", offsetof(ExposureAveragePush, maxEv) },
                     { "brightenSpeed", offsetof(ExposureAveragePush, brightenSpeed) },
                     { "darkenSpeed", offsetof(ExposureAveragePush, darkenSpeed) },
                     { "compensationEv", offsetof(ExposureAveragePush, compensationEv) } },
                   sizeof(ExposureAveragePush), "ExposureAverage.comp's push block matches ExposureAveragePush");

    testFieldOrder(blockFields(comp, exposureBlockHead),
                   { { "adaptedLogLuminance", offsetof(ExposureState, adaptedLogLuminance) },
                     { "scale", offsetof(ExposureState, scale) },
                     { "initialized", offsetof(ExposureState, initialized) } },
                   sizeof(ExposureState), "ExposureAverage.comp's exposure buffer matches ExposureState");
  }

  // Removes the one occurrence of a statement; false when there is not exactly one
  bool takeOnce(std::string& text,
                const std::string& statement)
  {
    const size_t at = text.find(statement);

    if (at == std::string::npos)
    {
      return false;
    }

    text.erase(at, statement.size());

    return text.find(statement) == std::string::npos;
  }

  // The dither has its switch and writes the color channels only, so the alpha stays the 1 tonemapToDisplay gave
  void testDisplayWrites(std::string frag,
                         const char* name)
  {
    const size_t guard = frag.find("if (pc.dither != 0u)");
    const bool ordered = guard != std::string::npos && frag.find("outColor = tonemapToDisplay(") < guard
      && guard < frag.find("outColor.rgb = ditherToDisplay(");
    const bool statements = takeOnce(frag, "out vec4 outColor;")
      && takeOnce(frag, "outColor = tonemapToDisplay(")
      && takeOnce(frag, "outColor.rgb = ditherToDisplay(outColor.rgb, ");

    check(ordered && statements && frag.find("outColor") == std::string::npos, name);
  }

} // namespace

int main()
{
  testScale();
  testLuminanceBin();
  testBinRoundTrip();
  testHistogramAverage();
  testAdaptation();
  testAutomaticExposure();
  testClampOperator();
  testReinhard();
  testAcesAndNeutral();
  testAcesGolden();
  testNeutralGreyGolden();
  testNeutralSaturatedGolden();
  testSampleCount();
  testSettings();
  testEvLimits();
  testDisplayIsOpaque();
  testDisplayEncodes();

  const std::string exposureGlsl = readFile(VKE_EXPOSURE_GLSL);
  const std::string tonemapGlsl = readFile(VKE_TONEMAP_GLSL);

  testExposureGlsl(exposureGlsl);
  testHistogramGlsl(exposureGlsl, readFile(VKE_EXPOSURE_HISTOGRAM_COMP));
  testLuminanceWeightsGlsl(exposureGlsl);
  testTonemapGlsl(tonemapGlsl);
  testAcesGlsl(tonemapGlsl);
  testNeutralGlsl(tonemapGlsl);
  testTonemapBlocks(readFile(VKE_TONEMAP_FRAG));
  testDisplayWrites(readFile(VKE_TONEMAP_FRAG), "Tonemap.frag writes only what tonemapToDisplay returns, dithered in color");
  testDisplayWrites(readFile(VKE_TONEMAP_BLOOM_FRAG), "TonemapBloom.frag writes only what tonemapToDisplay returns, dithered in color");
  testAverageBlocks(readFile(VKE_EXPOSURE_AVERAGE_COMP));

  std::cout << g_checks << " checks, " << g_failures << " failures\n";

  return g_failures == 0 ? 0 : 1;
}
