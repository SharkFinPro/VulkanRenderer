// Headless checks of the volumetric fog: the froxel slice mapping, the integration step, the phase function, the height
// density (Fog.h, mirrored by shaders/post/Fog.glsl), the ambient from the sky, the settings rules and defaults, the apply
// pass's blend, and the shader constants, expressions and uniform block the C++ side relies on. No engine, no GPU:
// ctest runs this.
#include "components/renderingManager/Fog.h"
#include "components/renderingManager/PostProcess.h"
#include "components/renderingManager/Sky.h"
#include <glm/geometric.hpp>
#include <array>
#include <cctype>
#include <cmath>
#include <fstream>
#include <iostream>
#include <limits>
#include <regex>
#include <sstream>
#include <string>
#include <vector>

namespace {

  using namespace vke;

  // The colors as the settings give them
  constexpr LightingSpace unchanged = LightingSpace::display;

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

  void testGrid()
  {
    const FogGrid exact = fogGrid(1920, 1088);
    const FogGrid rounded = fogGrid(3840, 2160);
    const FogGrid tiny = fogGrid(1, 1);

    check(exact.width == 120 && exact.height == 68, "a multiple of the tile size");
    check(rounded.width == 240 && rounded.height == 135, "4K");
    check(tiny.width == 1 && tiny.height == 1, "a partial tile is a tile");
    check(exact.slices == s_fogSliceCount, "full detail slices");

    const FogGrid low = fogGrid(3840, 2160, FogDetail::low);

    check(low.width == 120 && low.height == 68 && low.slices == 32, "low detail: tiles twice as wide, half the slices");
  }

  void testRange()
  {
    // Near, far, max distance, start, end
    constexpr std::array<std::array<float, 5>, 3> cases {{
      { 0.1f, 1000.0f, 100.0f, 0.1f, 100.0f },
      { 0.1f, 50.0f, 100.0f, 0.1f, 50.0f },
      { 1.0f, 1000.0f, 0.5f, 1.0f, 2.0f }
    }};

    for (const auto& c : cases)
    {
      const FogRange range = fogRange(c[0], c[1], c[2]);

      check(nearly(range.start, c[3]) && nearly(range.end, c[4]),
            "the near plane to maxDistance, cut at the far plane");
    }
  }

  void testSliceEnds()
  {
    constexpr FogRange range { 0.1f, 100.0f };
    constexpr float slices = static_cast<float>(s_fogSliceCount);

    check(nearly(fogSliceDistance(0.0f, range), range.start), "slice 0 is the near end");
    check(nearly(fogSliceDistance(slices, range), range.end, 1e-3f), "the last slice ends at the far end");
    check(nearly(fogSliceDistance(32.0f, range), std::sqrt(range.start * range.end), 1e-4f),
          "the middle slice is at the geometric mean, not the arithmetic one");
    check(fogDistanceSlice(0.01f, range) == 0.0f, "nearer than the volume clamps to 0");
    check(fogDistanceSlice(1000.0f, range) == slices, "beyond the volume clamps to the last slice");
  }

  void testSliceRoundTrip()
  {
    constexpr FogRange range { 0.1f, 100.0f };
    bool roundTrip = true;
    bool monotonic = true;
    float previous = 0.0f;

    for (uint32_t i = 0; i <= 2 * s_fogSliceCount; ++i)
    {
      const float slice = 0.5f * static_cast<float>(i);
      const float distance = fogSliceDistance(slice, range);

      roundTrip = roundTrip && nearly(fogDistanceSlice(distance, range), slice, 1e-3f);
      monotonic = monotonic && distance > previous;
      previous = distance;
    }

    check(roundTrip, "distance to slice inverts slice to distance");
    check(monotonic, "the distance grows with the slice");
  }

  void testSampleCoordinate()
  {
    constexpr float slices = static_cast<float>(s_fogSliceCount);

    check(nearly(fogSampleCoordinate(1.0f), 0.5f / slices), "the end of slice 0 is the first texel's center");
    check(nearly(fogSampleCoordinate(0.25f), 0.5f / slices), "before it, the first texel");
    check(nearly(fogSampleCoordinate(slices), 1.0f - 0.5f / slices), "the far end is the last texel's center");
  }

  void testThinStep()
  {
    const FogPath empty = integrateFogStep({}, glm::vec3(2.0f), 0.0f, 3.0f);
    const FogPath thin = integrateFogStep({}, glm::vec3(2.0f), 1e-7f, 3.0f);

    check(empty.inScatter.x == 6.0f && empty.transmittance == 1.0f, "without extinction the step is S * dz");
    check(nearly(thin.inScatter.x, 6.0f) && nearly(thin.transmittance, 1.0f), "and so as extinction goes to 0");
  }

  void testHomogeneousMedium()
  {
    constexpr float extinction = 0.3f;
    constexpr float scattering = 0.2f;
    constexpr int steps = 16;
    constexpr float length = 0.75f;
    FogPath path;

    for (int i = 0; i < steps; ++i)
    {
      path = integrateFogStep(path, glm::vec3(scattering), extinction, length);
    }

    const float passed = std::exp(-extinction * length * steps);

    check(nearly(path.transmittance, passed), "the transmittance is the product of the steps'");
    check(nearly(path.inScatter.x, scattering * (1.0f - passed) / extinction, 1e-4f),
          "a homogeneous medium matches the closed form");
  }

  void testStepOrder()
  {
    const FogPath near = integrateFogStep({}, glm::vec3(1.0f), 0.5f, 1.0f);
    const FogPath both = integrateFogStep(near, glm::vec3(1.0f), 2.0f, 1.0f);
    const FogPath far = integrateFogStep({}, glm::vec3(1.0f), 2.0f, 1.0f);

    check(nearly(both.transmittance, near.transmittance * far.transmittance), "transmittances multiply");
    check(nearly(both.inScatter.x, near.inScatter.x + near.transmittance * far.inScatter.x),
          "the farther step is dimmed by the nearer");
  }

  // The integral over the sphere by the midpoint rule in cos(theta)
  float phaseIntegral(const float g)
  {
    constexpr int steps = 20000;
    double sum = 0.0;

    for (int i = 0; i < steps; ++i)
    {
      const float cosTheta = -1.0f + 2.0f * (static_cast<float>(i) + 0.5f) / steps;

      sum += henyeyGreenstein(cosTheta, g);
    }

    return static_cast<float>(sum * (2.0 / steps) * 2.0 * 3.14159265358979);
  }

  void testPhase()
  {
    for (const float g : { -0.9f, -0.3f, 0.0f, 0.6f, 0.9f })
    {
      check(nearly(phaseIntegral(g), 1.0f, 1e-3f), "the phase integrates to 1, an average of 1 / (4 pi)");
    }

    const float isotropic = 1.0f / (4.0f * 3.14159265f);

    check(nearly(henyeyGreenstein(-1.0f, 0.0f), isotropic) && nearly(henyeyGreenstein(1.0f, 0.0f), isotropic),
          "g = 0 is isotropic");
    check(henyeyGreenstein(1.0f, 0.6f) > henyeyGreenstein(-1.0f, 0.6f), "positive g scatters toward the light");
  }

  void testHeightDensity()
  {
    check(fogHeightDensity(0.02f, 0.1f, 5.0f, -10.0f) == 0.02f, "constant below the base height");
    check(fogHeightDensity(0.02f, 0.1f, 5.0f, 5.0f) == 0.02f, "the density at the base height");
    check(nearly(fogHeightDensity(0.02f, 0.1f, 5.0f, 15.0f), 0.02f * std::exp(-1.0f), 1e-7f), "exponential above");
    check(fogHeightDensity(0.02f, 0.0f, 5.0f, 500.0f) == 0.02f, "no falloff is homogeneous");
  }

  void testDefaults()
  {
    const FogSettings fog;

    check(fog.density == 0.005f && fog.ambientIntensity == 0.25f, "the default density and ambient intensity");
  }

  // The sphere's mean of the sky: 1 - |y| is uniform over it, so the mean of its sixth power is 1 / 7
  void testSkyAmbient()
  {
    SkySettings sky;
    const glm::vec3 expected = sky.zenithColor + (sky.horizonColor - sky.zenithColor) / 7.0f;

    check(glm::distance(fogSkyAmbient(sky, unchanged), expected) < 0.02f,
          "the sky's ambient is its mean over the sphere");

    sky.groundColor = glm::vec3(0.0f);
    const glm::vec3 withoutGround = expected - glm::vec3(3.0f / 7.0f) * sky.zenithColor;
    check(glm::distance(fogSkyAmbient(sky, unchanged), withoutGround) < 0.02f, "the ground color fills its lower half");

    SkySettings even;
    even.zenithColor = even.horizonColor = even.groundColor = glm::vec3(0.5f);
    check(glm::distance(fogSkyAmbient(even, LightingSpace::linear), glm::vec3(0.21404f)) < 1e-4f,
          "the linear ambient is that of the sky as the scene holds it");

    // Black to white by the sixth power of 1 - |y|, which is uniform over the sphere
    SkySettings band;
    band.zenithColor = band.groundColor = glm::vec3(0.0f);
    band.horizonColor = glm::vec3(1.0f);
    float mean = 0.0f;

    for (int i = 0; i < 1000; ++i)
    {
      mean += vke::linearFromSrgb(std::pow((static_cast<float>(i) + 0.5f) / 1000.0f, 6.0f)) / 1000.0f;
    }

    check(glm::distance(fogSkyAmbient(band, LightingSpace::linear), glm::vec3(mean)) < 0.02f,
          "the gradient mixes before it is converted");

    even.zenithColor = even.horizonColor = even.groundColor = glm::vec3(4.0f, 2.0f, 0.0f);
    check(glm::distance(fogSkyAmbient(even, LightingSpace::linear), glm::vec3(4.0f, 2.0f, 0.0f)) < 1e-4f,
          "a sky past white scatters what it shows");

    const glm::vec3 before = fogSkyAmbient(sky, unchanged);
    sky.disc = { .enabled = true, .color = glm::vec3(100.0f), .glowIntensity = 1.0f, .glowFalloff = 1.0f };
    sky.stars.enabled = true;
    check(fogSkyAmbient(sky, unchanged) == before, "the disc and the stars leave it alone");
  }

  void testFogActive()
  {
    FogSettings fog;

    check(!fogActive(fog) && !velocityWanted(PostProcessSettings {}, ViewShading::forward), "off by default");

    fog.enabled = true;
    check(fogActive(fog), "enabled with a density");

    PostProcessSettings settings;
    settings.fog = fog;
    check(velocityWanted(settings, ViewShading::forward), "fog wants the depth prepass");

    fog.density = 0.0f;
    check(!fogActive(fog), "no density, no fog");
  }

  struct Field {
    float FogSettings::* member;
    float value;
    bool valid;
  };

  void testSettingsFields()
  {
    constexpr float nan = std::numeric_limits<float>::quiet_NaN();
    constexpr float infinity = std::numeric_limits<float>::infinity();

    const std::vector<Field> fields {
      { &FogSettings::density, 0.0f, true }, { &FogSettings::density, -0.1f, false },
      { &FogSettings::density, nan, false }, { &FogSettings::density, 11.0f, false },
      { &FogSettings::heightFalloff, -0.1f, false }, { &FogSettings::heightFalloff, 0.0f, true },
      { &FogSettings::baseHeight, -100.0f, true }, { &FogSettings::baseHeight, infinity, false },
      { &FogSettings::anisotropy, -0.94f, true }, { &FogSettings::anisotropy, 0.95f, false },
      { &FogSettings::anisotropy, -0.95f, false }, { &FogSettings::anisotropy, nan, false },
      { &FogSettings::maxDistance, 0.0f, false }, { &FogSettings::maxDistance, infinity, false },
      { &FogSettings::ambientIntensity, 0.0f, true }, { &FogSettings::ambientIntensity, -1.0f, false }
    };

    for (const Field& field : fields)
    {
      PostProcessSettings settings;
      settings.fog.*field.member = field.value;

      check(isValidPostProcessSettings(settings) == field.valid, "a fog field against its range");
    }
  }

  void testAlbedo()
  {
    FogSettings fog;

    for (const float value : { -0.1f, 1.1f, std::numeric_limits<float>::quiet_NaN() })
    {
      fog.albedo = { 1.0f, value, 1.0f };
      check(!isValidFogSettings(fog), "albedo lies in [0, 1]");
    }
  }

  std::string readFile(const char* path)
  {
    std::ifstream file(path);
    std::stringstream buffer;
    buffer << file.rdbuf();

    return buffer.str();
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

  bool constantEquals(const std::string& glsl,
                      const std::string& name,
                      const float value)
  {
    const std::regex pattern("const\\s+float\\s+" + name + "\\s*=\\s*([0-9.e+-]+)\\s*;");
    std::smatch match;

    return std::regex_search(glsl, match, pattern) && std::fabs(std::stof(match[1].str()) - value) <= value * 1e-6f;
  }

  // Low detail's slices are twice as thick in slice coordinates but cover the same range, so the same medium gives the
  // same fog at both
  void testDetail()
  {
    const FogRange range = fogRange(0.1f, 1000.0f, 100.0f);
    const auto path = [&range](const uint32_t slices) {
      FogPath result;

      for (uint32_t slice = 0; slice < slices; ++slice)
      {
        const float length = fogSliceDistance(static_cast<float>(slice + 1), range, slices)
          - fogSliceDistance(static_cast<float>(slice), range, slices);

        result = integrateFogStep(result, glm::vec3(0.05f), 0.05f, length);
      }

      return result;
    };

    const FogPath full = path(s_fogSliceCount);
    const FogPath low = path(s_fogLowSliceCount);

    check(nearly(full.transmittance, low.transmittance, 1e-4f) && nearly(full.inScatter.x, low.inScatter.x, 1e-4f),
          "a uniform medium looks the same at low detail");
    check(nearly(fogSliceDistance(16.0f, range, s_fogLowSliceCount), fogSliceDistance(32.0f, range), 1e-4f),
          "half way is half way");
    check(nearly(fogDistanceSlice(1000.0f, range, s_fogLowSliceCount), 32.0f), "the last low slice");
    check(isValidFogSettings({ .detail = FogDetail::low }), "low detail is valid");
    check(!isValidFogSettings({ .detail = static_cast<FogDetail>(2) }), "an unknown detail is not");
  }

  void testShaderConstants()
  {
    const std::string glsl = readFile(VKE_FOG_GLSL);

    check(!glsl.empty(), "Fog.glsl is readable");
    check(constantEquals(glsl, "FOG_THIN_STEP", s_fogThinStep), "FOG_THIN_STEP");
    check(contains(glsl, "#include \"../common/LightUnits.glsl\""), "the light units' shader side is included");
    check(constantEquals(glsl, "FOG_DITHER_SLICES", s_fogDitherSlices), "FOG_DITHER_SLICES");
  }

  void testShaderFunctions()
  {
    const std::string glsl = readFile(VKE_FOG_GLSL);

    check(contains(glsl, "fog.range.x * pow(fog.range.y / fog.range.x, slice / fog.range.w)"), "slice to distance");
    check(contains(glsl, "fog.range.w * log(max(dist, fog.range.x) / fog.range.x) / log(fog.range.y / fog.range.x)")
          && contains(glsl, "return min(slice, fog.range.w);"), "distance to slice");
    check(contains(glsl, "(max(slice, 1.0) - 0.5) / fog.range.w"), "the sample coordinate");
    check(contains(glsl, "fog.medium.x * exp(-fog.medium.y * max(y - fog.medium.z, 0.0))"), "the height density");
    check(contains(glsl, "1.0 + g * g - 2.0 * g * cosTheta")
          && contains(glsl, "(1.0 - g * g) / (4.0 * FOG_PI * base * sqrt(base))"), "the phase function");
  }

  void testShaderIntegration()
  {
    const std::string comp = readFile(VKE_FOG_INTEGRATE_COMP);

    check(contains(comp, "opticalDepth < FOG_THIN_STEP ? stepLength : (1.0 - passed) / scattering.a"),
          "the step's weight, guarded as extinction goes to 0");
    check(contains(comp, "inScatter += scattering.rgb * (weight * transmittance);")
          && contains(comp, "transmittance *= passed;"), "front to back");

  }

  void testShaderInject()
  {
    const std::string comp = readFile(VKE_FOG_INJECT_GLSL);

    check(contains(comp, "henyeyGreenstein(dot(viewDirection, toLight), fog.albedoAnisotropy.w)"),
          "the phase's angle is between the view ray and the direction to the light");
    check(contains(comp, "(vec2(froxel.xy) + 0.5) / vec2(size.xy)")
          && contains(comp, "fogSliceDistance(float(froxel.z) + 0.5)"), "a froxel is lit at its center");
    check(contains(comp, "color * (diffuse * LIGHT_IRRADIANCE_PER_INTENSITY * phase)"), "the irradiance factor");
    check(contains(comp, "vec3 scattering = fog.albedoAnisotropy.rgb * extinction;")
          && contains(comp, "vec4(light * scattering, extinction)"), "scattering is albedo times extinction");
    check(contains(comp, "vec3 light = fog.ambient.rgb;"), "the sky's ambient comes from the uniform block");
  }

  // The raster variant shadows the shared body's lights from the shadow maps
  void testShaderInjectRaster()
  {
    const std::string comp = readFile(VKE_FOG_INJECT_COMP);

    check(contains(comp, "#include \"FogInject.glsl\""), "the raster inject includes the shared body");
    check(contains(comp, "return pointLightShadow(i, position, toLight);")
          && contains(comp, "return spotLightShadow(i, position, toLight);")
          && contains(comp, "return directionalLightShadow(i, position, toLight);"), "its three map lookups");
  }

  // The traced variant shadows them with ray queries, and reads no map
  void testShaderInjectTraced()
  {
    const std::string comp = readFile(VKE_FOG_INJECT_TRACED_COMP);

    check(contains(comp, "#include \"FogInject.glsl\""), "the traced inject includes the shared body");
    check(contains(comp, "shadowMapOf(shadow) != noShadowsIndex"), "a light that casts no shadows traces no ray");
    check(contains(comp, "isOccluded(1, shadowCullMaskOf(shadow), position, toLight, lightDistance)")
          && contains(comp, "isOccludedAlongDirection(1, shadowCullMaskOf(shadow), position, toLight)"),
          "shadow ray queries");
    check(contains(comp, "fog.ambient.w != 0.0"), "a view without directional shadows has none in its fog");
    check(!contains(comp, "ShadowMaps[") && !contains(comp, "LightShadow("), "no shadow map is read");
  }

  void testShaderGroupSize()
  {
    const std::string expected = "layout(local_size_x = " + std::to_string(s_fogGroupSize)
      + ", local_size_y = " + std::to_string(s_fogGroupSize) + ",";

    for (const char* path : { VKE_FOG_INJECT_GLSL, VKE_FOG_INTEGRATE_COMP })
    {
      check(contains(readFile(path), expected.c_str()), "the dispatch's group size is the shader's");
    }
  }

  void testShaderApply()
  {
    const std::string frag = readFile(VKE_FOG_APPLY_FRAG);

    const std::string sample = readFile(VKE_FOG_SAMPLE_GLSL);

    check(contains(frag, "if (depth >= 1.0) { return fog.range.y; }"), "the sky is at the volume's far end");
    check(contains(frag, "return fogDepthDistance(uv, depth);")
          && contains(sample, "return length(position.xyz / position.w);"), "a surface is at its radial distance");
    check(contains(frag, "(ditherNoise(pixel) - 0.5) * FOG_DITHER_SLICES"), "the dither");
    check(contains(frag, "outColor = vec4(path.rgb, path.a);"), "the output is in-scatter and transmittance");
  }

  void testShaderSample()
  {
    const std::string sample = readFile(VKE_FOG_SAMPLE_GLSL);

    check(contains(sample, "return mix(vec4(0.0, 0.0, 0.0, 1.0), path, min(slice, 1.0));"),
          "the path to the start of the volume is empty");
    check(contains(sample, "return fogPathTo(uv, fogDistanceSlice(fogDepthDistance(uv, depth)));"),
          "a fragment takes the path to its own distance");
    check(contains(sample, "return color * path.a + path.rgb;"), "a blended color");
    check(contains(sample, "return color * path.a;"), "an added color");
  }

  // A draw over the fogged scene must come out as if the fog had been applied over the finished picture, for one at the
  // same distance as what is behind it
  void testBlendedDraws()
  {
    const FogPath path = integrateFogStep({}, glm::vec3(0.2f, 0.3f, 0.4f), 0.5f, 2.0f);
    const glm::vec3 behind(1.0f, 2.0f, 3.0f);
    const glm::vec3 color(0.5f, 0.25f, 4.0f);
    const float alpha = 0.3f;

    const glm::vec3 blended = glm::mix(fogBlendedColor(behind, path), fogBlendedColor(color, path), alpha);
    const glm::vec3 added = fogBlendedColor(behind, path) + fogAddedColor(color, path) * alpha;

    check(glm::distance(blended, fogBlendedColor(glm::mix(behind, color, alpha), path)) < 1e-5f, "alpha blending");
    check(glm::distance(added, fogBlendedColor(behind + color * alpha, path)) < 1e-5f, "adding");
  }

  // The apply pass's blend, with the factors checked below
  glm::vec4 blendFog(const glm::vec4& source,
                     const glm::vec4& destination)
  {
    return { glm::vec3(source) + glm::vec3(destination) * source.a, destination.a };
  }

  void testBlend()
  {
    const std::string states = squash(readFile(VKE_PIPELINE_STATES_H));
    const size_t begin = states.find("colorBlendAttachmentFog{");
    const std::string fog =
      begin == std::string::npos ? std::string() : states.substr(begin, states.find('}', begin) - begin);

    check(contains(fog, ".srcColorBlendFactor = vk::BlendFactor::eOne,")
          && contains(fog, ".dstColorBlendFactor = vk::BlendFactor::eSrcAlpha,"), "the color factors");
    check(contains(fog, ".srcAlphaBlendFactor = vk::BlendFactor::eZero,")
          && contains(fog, ".dstAlphaBlendFactor = vk::BlendFactor::eOne,"), "the destination keeps its alpha");

    const FogPath path = integrateFogStep({}, glm::vec3(0.2f, 0.3f, 0.4f), 0.5f, 2.0f);
    const glm::vec4 color(1.0f, 2.0f, 3.0f, 0.75f);
    const glm::vec4 result = blendFog({ path.inScatter, path.transmittance }, color);

    check(glm::distance(glm::vec3(result), glm::vec3(color) * path.transmittance + path.inScatter) < 1e-6f
          && result.a == color.a, "the blend composes color * transmittance + inScatter");
  }

  // The names of the uniform block's members, in order
  std::vector<std::string> blockFields(const std::string& glsl)
  {
    const std::regex block(R"(uniform\s+Fog\s*\{([^}]*)\}\s*fog;)");
    std::smatch body;

    if (!std::regex_search(glsl, body, block))
    {
      return {};
    }

    const std::string members = body[1].str();
    const std::regex member(R"((mat4|vec4)\s+(\w+)\s*;)");
    std::vector<std::string> names;

    for (std::sregex_iterator it(members.begin(), members.end(), member), end; it != end; ++it)
    {
      names.push_back((*it)[2].str());
    }

    return names;
  }

  void testShaderBlock()
  {
    check((blockFields(readFile(VKE_FOG_GLSL))
           == std::vector<std::string> { "inverseProjection", "inverseView", "albedoAnisotropy", "medium", "range",
                                        "ambient" }),
          "the uniform block's fields, in the order of FogUniform");
  }

} // namespace

int main()
{
  testGrid();
  testRange();
  testSliceEnds();
  testSliceRoundTrip();
  testSampleCoordinate();
  testThinStep();
  testHomogeneousMedium();
  testStepOrder();
  testPhase();
  testHeightDensity();
  testDefaults();
  testSkyAmbient();
  testFogActive();
  testSettingsFields();
  testAlbedo();
  testDetail();
  testShaderConstants();
  testShaderFunctions();
  testShaderIntegration();
  testShaderInject();
  testShaderInjectRaster();
  testShaderInjectTraced();
  testShaderGroupSize();
  testShaderApply();
  testShaderSample();
  testBlendedDraws();
  testBlend();
  testShaderBlock();

  if (g_failures == 0)
  {
    std::cout << "fog: " << g_checks << " checks passed\n";
    return 0;
  }

  std::cout << "fog: " << g_failures << " of " << g_checks << " checks failed\n";
  return 1;
}
