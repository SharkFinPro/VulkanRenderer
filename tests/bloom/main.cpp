// Headless checks of bloom: the size of its image chain, the soft threshold and Karis weight, the settings rules, and the
// shader constants and push constant blocks the C++ side mirrors. No engine, no GPU: ctest runs this.
#include "components/renderingManager/Bloom.h"
#include "components/renderingManager/PostProcess.h"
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

  struct MipCase {
    BloomExtent view;
    uint32_t levels;
    const char* name;
  };

  void testMipCount()
  {
    const std::array cases {
      MipCase { { 1, 1 }, 1, "a 1 x 1 view has one level" },
      MipCase { { 0, 0 }, 1, "an empty view has one level" },
      MipCase { { 16, 16 }, 1, "16 x 16: level 0 is 8 x 8, the next 4 x 4 is too small" },
      MipCase { { 32, 32 }, 2, "32 x 32: 16, 8" },
      MipCase { { 64, 64 }, 3, "64 x 64: 32, 16, 8" },
      MipCase { { 800, 600 }, 6, "800 x 600 fills the six levels" },
      MipCase { { 1920, 1080 }, 6, "1920 x 1080 has six levels" },
      MipCase { { 3840, 2160 }, 6, "3840 x 2160 has six levels" },
      MipCase { { 10000, 16 }, 1, "a thin view is limited by its small side" },
      MipCase { { 16, 10000 }, 1, "a thin tall view is limited by its small side" },
      MipCase { { 10000, 40 }, 2, "20 then 10 on the small side: 2 levels" },
      MipCase { { 1, 10000 }, 1, "one pixel wide has one level" },
    };

    for (const MipCase& c : cases)
    {
      check(bloomMipCount(c.view) == c.levels, c.name);
    }
  }

  void testLevelExtents()
  {
    const BloomExtent view { 1921, 1081 };

    check(bloomLevelExtent(view, 0) == BloomExtent { 961, 541 }, "level 0 is half the view, rounded up");
    check(bloomLevelExtent(view, 1) == BloomExtent { 480, 270 }, "level 1 halves again, rounded down like a mip level");
    check(bloomLevelExtent({ 1, 1 }, 0) == BloomExtent { 1, 1 }, "a 1 x 1 view has a 1 x 1 level");
    check(bloomLevelExtent({ 1, 1 }, 5) == BloomExtent { 1, 1 }, "an extent never falls under 1");

    bool halves = true;
    bool bigEnough = true;

    for (const BloomExtent size : { BloomExtent { 1920, 1080 }, BloomExtent { 3840, 2160 }, BloomExtent { 777, 333 } })
    {
      const uint32_t levels = bloomMipCount(size);

      for (uint32_t level = 1; level < levels; ++level)
      {
        const BloomExtent above = bloomLevelExtent(size, level - 1);
        const BloomExtent here = bloomLevelExtent(size, level);

        halves = halves && here.width == std::max(1u, above.width / 2) && here.height == std::max(1u, above.height / 2);
        bigEnough = bigEnough && std::min(here.width, here.height) >= s_bloomMinLevelExtent;
      }
    }

    check(halves, "each level is half the one above, rounded down");
    check(bigEnough, "no level past the first has a side under the minimum");
  }

  void testThresholdWeight()
  {
    constexpr float threshold = 1.0f;
    constexpr float knee = 0.5f;
    constexpr float lowEdge = threshold - knee * threshold;
    constexpr float highEdge = threshold + knee * threshold;

    check(bloomThresholdWeight(0.0f, threshold, knee) == 0.0f, "black contributes nothing");
    check(bloomThresholdWeight(lowEdge - 0.01f, threshold, knee) == 0.0f, "below the knee nothing glows");
    check(nearly(bloomThresholdWeight(lowEdge, threshold, knee), 0.0f), "the weight is 0 at the knee's lower edge");

    const float well = 4.0f;
    check(nearly(bloomThresholdWeight(well, threshold, knee), (well - threshold) / well),
          "well above the knee the weight is (brightness - threshold) / brightness");

    const float eps = 1e-4f;
    check(nearly(bloomThresholdWeight(lowEdge - eps, threshold, knee), bloomThresholdWeight(lowEdge + eps, threshold, knee),
                 1e-3f), "continuous at the knee's lower edge");
    check(nearly(bloomThresholdWeight(highEdge - eps, threshold, knee), bloomThresholdWeight(highEdge + eps, threshold, knee),
                 1e-3f), "continuous at the knee's upper edge");

    bool monotonic = true;
    float previous = 0.0f;

    for (float brightness = 0.0f; brightness < 20.0f; brightness += 0.01f)
    {
      const float weight = bloomThresholdWeight(brightness, threshold, knee);

      monotonic = monotonic && weight >= previous - 1e-6f && weight >= 0.0f && weight <= 1.0f;
      previous = weight;
    }

    check(monotonic, "the weight grows with brightness and stays within [0, 1]");
  }

  void testHardThreshold()
  {
    check(bloomThresholdWeight(0.99f, 1.0f, 0.0f) == 0.0f, "knee 0: below the threshold nothing glows");
    check(bloomThresholdWeight(1.0f, 1.0f, 0.0f) == 0.0f, "knee 0: the threshold itself contributes nothing");
    check(nearly(bloomThresholdWeight(2.0f, 1.0f, 0.0f), 0.5f), "knee 0: above it the excess glows");
    check(std::isfinite(bloomThresholdWeight(0.0f, 0.0f, 0.0f)), "threshold 0 and knee 0 stay finite at black");
    check(nearly(bloomThresholdWeight(3.0f, 0.0f, 0.5f), 1.0f), "threshold 0: everything glows");
    check(std::isfinite(bloomThresholdWeight(1.0f, 1.0f, 1.0f)), "knee 1 stays finite");
  }

  void testKarisWeight()
  {
    check(bloomKarisWeight(0.0f) == 1.0f, "the Karis weight of black is 1");
    check(nearly(bloomKarisWeight(1.0f), 0.5f), "the Karis weight of luma 1 is 1/2");
    check(nearly(bloomKarisWeight(9.0f), 0.1f), "the Karis weight of luma 9 is 1/10");
    check(bloomKarisWeight(100.0f) < bloomKarisWeight(10.0f), "brighter groups weigh less");
    check(nearly(bloomLuma({ 1.0f, 1.0f, 1.0f }), 1.0f), "the luma of white is 1");
    check(nearly(bloomLuma({ 0.0f, 1.0f, 0.0f }), s_luminanceWeights[1]), "the luma of green is its weight");
  }

  void testFilterWeights()
  {
    check(nearly(s_bloomCenterWeight + 4.0f * s_bloomCornerWeight, 1.0f, 1e-7f), "the 13 tap weights sum to 1");
    check(nearly(4.0f * s_bloomTentCorner + 4.0f * s_bloomTentEdge + s_bloomTentCenter, 1.0f, 1e-7f),
          "the tent weights sum to 1");
  }

  void testSettingsTable()
  {
    struct Case {
      void (*change)(BloomSettings&);
      bool valid;
      const char* name;
    };

    const std::array cases {
      Case { [](BloomSettings&) {}, true, "the defaults are valid" },
      Case { [](BloomSettings& b) { b.enabled = true; }, true, "enabling is valid" },
      Case { [](BloomSettings& b) { b.intensity = 0.0f; }, true, "intensity 0 is valid" },
      Case { [](BloomSettings& b) { b.intensity = -0.1f; }, false, "a negative intensity is rejected" },
      Case { [](BloomSettings& b) { b.intensity = 100.0f; }, true, "a large intensity is valid" },
      Case { [](BloomSettings& b) { b.threshold = 0.0f; }, true, "threshold 0 is valid" },
      Case { [](BloomSettings& b) { b.threshold = -1.0f; }, false, "a negative threshold is rejected" },
      Case { [](BloomSettings& b) { b.knee = 0.0f; }, true, "knee 0 is valid" },
      Case { [](BloomSettings& b) { b.knee = 1.0f; }, true, "knee 1 is valid" },
      Case { [](BloomSettings& b) { b.knee = 1.01f; }, false, "a knee over 1 is rejected" },
      Case { [](BloomSettings& b) { b.knee = -0.01f; }, false, "a negative knee is rejected" },
      Case { [](BloomSettings& b) { b.radius = 0.0f; }, false, "radius 0 is rejected" },
      Case { [](BloomSettings& b) { b.radius = 0.25f; }, true, "radius 0.25 is valid" },
      Case { [](BloomSettings& b) { b.radius = s_maxBloomRadius; }, true, "the largest radius is valid" },
      Case { [](BloomSettings& b) { b.radius = 4.01f; }, false, "a radius over the largest is rejected" },
    };

    for (const Case& c : cases)
    {
      BloomSettings bloom;
      c.change(bloom);

      PostProcessSettings settings;
      settings.bloom = bloom;

      check(isValidBloomSettings(bloom) == c.valid && isValidPostProcessSettings(settings) == c.valid, c.name);
    }

  }

  void testSettingsExtremes()
  {
    const float nan = std::numeric_limits<float>::quiet_NaN();
    const float inf = std::numeric_limits<float>::infinity();

    for (const float bad : { nan, inf, -inf })
    {
      BloomSettings intensity;
      intensity.intensity = bad;
      BloomSettings threshold;
      threshold.threshold = bad;
      BloomSettings knee;
      knee.knee = bad;
      BloomSettings radius;
      radius.radius = bad;

      check(!isValidBloomSettings(intensity) && !isValidBloomSettings(threshold) && !isValidBloomSettings(knee)
            && !isValidBloomSettings(radius), "a NaN or infinite value is rejected");
    }

    check(!PostProcessSettings {}.bloom.enabled && PostProcessSettings {}.bloom.intensity == 0.05f
          && PostProcessSettings {}.bloom.threshold == 1.0f && PostProcessSettings {}.bloom.knee == 0.5f
          && PostProcessSettings {}.bloom.radius == 1.0f, "bloom is off by default, with its documented values");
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

  void testBloomGlsl(const std::string& glsl)
  {
    check(!glsl.empty(), "Bloom.glsl is readable");
    check(defineEquals(glsl, "BLOOM_EPSILON", s_bloomEpsilon), "BLOOM_EPSILON");
    check(defineEquals(glsl, "BLOOM_MAX_VALUE", s_bloomMaxValue), "BLOOM_MAX_VALUE");
    check(defineEquals(glsl, "BLOOM_CENTER_WEIGHT", s_bloomCenterWeight), "BLOOM_CENTER_WEIGHT");
    check(defineEquals(glsl, "BLOOM_CORNER_WEIGHT", s_bloomCornerWeight), "BLOOM_CORNER_WEIGHT");
    check(defineEquals(glsl, "BLOOM_TENT_CORNER", s_bloomTentCorner), "BLOOM_TENT_CORNER");
    check(defineEquals(glsl, "BLOOM_TENT_EDGE", s_bloomTentEdge), "BLOOM_TENT_EDGE");
    check(defineEquals(glsl, "BLOOM_TENT_CENTER", s_bloomTentCenter), "BLOOM_TENT_CENTER");
  }

  // The same curve and weight, written out in the shader
  void testBloomGlslFunctions(const std::string& glsl)
  {
    check(glsl.find("float softKnee = knee * threshold;") != std::string::npos, "the soft knee width");
    check(glsl.find("clamp(brightness - threshold + softKnee, 0.0, 2.0 * softKnee)") != std::string::npos,
          "the knee's ease input");
    check(glsl.find("soft * soft / (4.0 * softKnee + BLOOM_EPSILON)") != std::string::npos, "the knee's quadratic");
    check(glsl.find("max(soft, brightness - threshold) / max(brightness, BLOOM_EPSILON)") != std::string::npos,
          "the contribution is the larger of the knee and the excess, over the brightness");
    check(glsl.find("1.0 / (1.0 + luma)") != std::string::npos, "the Karis weight");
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

  // Every field is four bytes, so field i sits at offset 4 i in a push constant block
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

  void testPrefilterBlock(const std::string& frag)
  {
    check(!frag.empty(), "BloomPrefilter.frag is readable");

    testFieldOrder(blockFields(frag, pushBlockHead),
                   { { "invDestWidth", offsetof(BloomPrefilterPush, invDestWidth) },
                     { "invDestHeight", offsetof(BloomPrefilterPush, invDestHeight) },
                     { "automaticExposure", offsetof(BloomPrefilterPush, automaticExposure) },
                     { "exposureScale", offsetof(BloomPrefilterPush, exposureScale) },
                     { "threshold", offsetof(BloomPrefilterPush, threshold) },
                     { "knee", offsetof(BloomPrefilterPush, knee) } },
                   sizeof(BloomPrefilterPush), "BloomPrefilter.frag's push block matches BloomPrefilterPush");

    testFieldOrder(blockFields(frag, R"(buffer\s+Exposure)"),
                   { { "adaptedLogLuminance", offsetof(ExposureState, adaptedLogLuminance) },
                     { "scale", offsetof(ExposureState, scale) },
                     { "initialized", offsetof(ExposureState, initialized) } },
                   sizeof(ExposureState), "BloomPrefilter.frag's exposure buffer matches ExposureState");
  }

  void testFilterBlocks(const std::string& down,
                        const std::string& up)
  {
    check(!down.empty() && !up.empty(), "BloomDownsample.frag and BloomUpsample.frag are readable");

    testFieldOrder(blockFields(down, pushBlockHead),
                   { { "invDestWidth", offsetof(BloomDownsamplePush, invDestWidth) },
                     { "invDestHeight", offsetof(BloomDownsamplePush, invDestHeight) } },
                   sizeof(BloomDownsamplePush), "BloomDownsample.frag's push block matches BloomDownsamplePush");

    testFieldOrder(blockFields(up, pushBlockHead),
                   { { "invDestWidth", offsetof(BloomUpsamplePush, invDestWidth) },
                     { "invDestHeight", offsetof(BloomUpsamplePush, invDestHeight) },
                     { "radius", offsetof(BloomUpsamplePush, radius) } },
                   sizeof(BloomUpsamplePush), "BloomUpsample.frag's push block matches BloomUpsamplePush");
  }

  void testCompositeBlocks(const std::string& frag)
  {
    check(!frag.empty(), "TonemapBloom.frag is readable");

    testFieldOrder(blockFields(frag, pushBlockHead),
                   { { "tonemapOperator", offsetof(TonemapBloomPush, tonemapOperator) },
                     { "automaticExposure", offsetof(TonemapBloomPush, automaticExposure) },
                     { "exposureScale", offsetof(TonemapBloomPush, exposureScale) },
                     { "bloomIntensity", offsetof(TonemapBloomPush, bloomIntensity) } },
                   sizeof(TonemapBloomPush), "TonemapBloom.frag's push block matches TonemapBloomPush");

    check(offsetof(TonemapBloomPush, tonemapOperator) == offsetof(TonemapPush, tonemapOperator)
          && offsetof(TonemapBloomPush, automaticExposure) == offsetof(TonemapPush, automaticExposure)
          && offsetof(TonemapBloomPush, exposureScale) == offsetof(TonemapPush, exposureScale),
          "TonemapBloomPush starts as TonemapPush does");
  }

} // namespace

int main()
{
  testMipCount();
  testLevelExtents();
  testThresholdWeight();
  testHardThreshold();
  testKarisWeight();
  testFilterWeights();
  testSettingsTable();
  testSettingsExtremes();

  const std::string bloomGlsl = readFile(VKE_BLOOM_GLSL);

  testBloomGlsl(bloomGlsl);
  testBloomGlslFunctions(bloomGlsl);
  testPrefilterBlock(readFile(VKE_BLOOM_PREFILTER_FRAG));
  testFilterBlocks(readFile(VKE_BLOOM_DOWNSAMPLE_FRAG), readFile(VKE_BLOOM_UPSAMPLE_FRAG));
  testCompositeBlocks(readFile(VKE_TONEMAP_BLOOM_FRAG));

  if (g_failures == 0)
  {
    std::cout << "bloom: " << g_checks << " checks passed\n";
    return 0;
  }

  std::cout << "bloom: " << g_failures << " of " << g_checks << " checks failed\n";
  return 1;
}
