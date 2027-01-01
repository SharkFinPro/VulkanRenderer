// Headless checks of the lighting space: utilities/LightingSpace.h, its mirror in shaders/common/SrgbTransfer.glsl,
// compiled as C++, and that the shaders convert their colors. No engine, no GPU: ctest runs this.
#include "components/pipelines/LightingSpecialization.h"
#include "utilities/LightingSpace.h"
#include <glm/glm.hpp>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iostream>
#include <iterator>
#include <limits>
#include <optional>
#include <string>

namespace shader {

  using namespace glm;

#include "shaders/common/SrgbTransfer.glsl"
#include "SceneColor.inl"
#include "shaders/common/LightShading.glsl"

} // namespace shader

namespace {

  using vke::LightingSpace;

  int g_checks = 0;
  int g_failures = 0;

  void check(const bool condition,
             const std::string& name)
  {
    ++g_checks;

    if (!condition)
    {
      ++g_failures;
      std::cout << "FAIL: " << name << '\n';
    }
  }

  bool near(const float a,
            const float b,
            const float tolerance = 1e-5f)
  {
    return std::fabs(a - b) <= tolerance;
  }

  bool near(const glm::vec3& a,
            const glm::vec3& b,
            const float tolerance = 1e-5f)
  {
    return near(a.x, b.x, tolerance) && near(a.y, b.y, tolerance) && near(a.z, b.z, tolerance);
  }

  void testKnownValues()
  {
    check(near(vke::linearFromSrgb(0.5f), 0.21404f), "0.5 decodes to 0.21404");
    check(near(vke::srgbFromLinear(0.21404f), 0.5f), "0.21404 encodes to 0.5");
    check(vke::linearFromSrgb(0.0f) == 0.0f && vke::srgbFromLinear(0.0f) == 0.0f, "0 stays 0");
    check(near(vke::linearFromSrgb(1.0f), 1.0f) && near(vke::srgbFromLinear(1.0f), 1.0f), "1 stays 1");
    check(near(vke::linearFromSrgb(0.04045f), vke::linearFromSrgb(std::nextafter(0.04045f, 1.0f)), 1e-6f),
          "decoding is continuous where its branches meet");
    check(near(vke::srgbFromLinear(0.0031308f), vke::srgbFromLinear(std::nextafter(0.0031308f, 1.0f)), 1e-6f),
          "encoding is continuous where its branches meet");
  }

  void testRoundTripAndOrder()
  {
    bool exact = true;
    bool rises = true;

    for (int i = 0; i < 256; ++i)
    {
      const float value = static_cast<float>(i) / 255.0f;
      const float decoded = vke::linearFromSrgb(value);

      exact = exact && std::lround(vke::srgbFromLinear(decoded) * 255.0f) == i;
      rises = rises && (i == 0 || decoded > vke::linearFromSrgb(static_cast<float>(i - 1) / 255.0f));
    }

    check(exact, "all 256 8-bit values survive the round trip");
    check(rises, "decoding is monotonic");
  }

  void testBrightColors()
  {
    const glm::vec3 color(1.0f, 0.5f, 0.25f);
    const glm::vec3 decoded = vke::linearFromSrgb(color);

    check(near(vke::linearFromSrgb(color * 8.0f), decoded * 8.0f, 1e-4f), "a color above 1 keeps its hue");
    check(near(vke::linearFromSrgb(glm::vec3(1000.0f)).x, 1000.0f, 1e-2f), "a bright white grows linearly");
    check(vke::linearFromSrgb(glm::vec3(-0.5f)).x == -0.5f / 12.92f, "a negative takes the linear branch");
  }

  void testSceneColor()
  {
    const glm::vec4 color(0.5f, 0.25f, 3.0f, 0.3f);

    check(vke::sceneColor(color, LightingSpace::linear).w == color.w, "alpha is not converted");

    const float nan = std::numeric_limits<float>::quiet_NaN();
    const std::array<glm::vec3, 3> values { glm::vec3(0.5f, -0.0f, nan), glm::vec3(1000.0f, 0.02f, 1.0f),
                                            glm::vec3(-1.0f, 0.73f, 0.0f) };
    bool unchanged = true;

    for (const glm::vec3& value : values)
    {
      const glm::vec3 converted = vke::sceneColor(value, LightingSpace::display);
      unchanged = unchanged && std::memcmp(&converted, &value, sizeof(value)) == 0;
    }

    check(unchanged, "the display space is the identity, bit for bit");
  }

  void testShaderAgrees()
  {
    bool agrees = true;

    for (int i = -100; i <= 4000; ++i)
    {
      const float value = static_cast<float>(i) / 1000.0f;
      const glm::vec3 color(value, value * 0.5f, 1.0f - value);

      agrees = agrees && near(shader::linearFromSrgb(value), vke::linearFromSrgb(value))
               && near(shader::srgbFromLinear(value), vke::srgbFromLinear(value))
               && near(shader::linearFromSrgb(color), vke::linearFromSrgb(color))
               && near(shader::srgbFromLinear(color).x, vke::srgbFromLinear(color.x));
    }

    check(agrees, "SrgbTransfer.glsl is LightingSpace.h");
  }

  void testShaderSpaces()
  {
    const glm::vec3 color(0.5f, 0.25f, 0.8f);

    shader::lightsInLinearSpace = false;
    check(shader::sceneColor(color) == color && shader::displayColor(color) == color,
          "SceneColor.glsl converts nothing in the display space");

    const glm::vec3 other(0.1f, 0.9f, 3.0f);
    const glm::vec3 mixed = glm::mix(color, other, 0.3f);
    check(near(shader::mixAsDisplayed(color, other, 0.3f), mixed), "a mix in the display space is a plain one");
    check(shader::sceneColorPastWhite(other) == other, "light past white stays in the display space");

    shader::lightsInLinearSpace = true;
    check(near(shader::sceneColor(color), vke::linearFromSrgb(color)), "SceneColor.glsl decodes in the linear space");
    check(near(shader::displayColor(shader::sceneColor(color)), color), "and encodes for the display");

    const glm::vec3 dim(0.1f, 0.9f, 0.0f);
    check(near(shader::mixAsDisplayed(shader::sceneColor(color), shader::sceneColor(dim), 0.3f),
               shader::sceneColor(glm::mix(color, dim, 0.3f))), "a mix as displayed shows the mix of what is shown");

    for (const glm::vec3& value : { color, other, glm::vec3(4.0f, 2.0f, 0.0f) })
    {
      check(near(shader::sceneColorPastWhite(value), vke::sceneColorPastWhite(value, LightingSpace::linear)),
            "sceneColorPastWhite is LightingSpace.h's");
    }

    check(near(vke::sceneColorPastWhite({ 4.0f, 2.0f, 0.5f }, LightingSpace::linear), { 4.0f, 2.0f, 0.21404f }),
          "past white each channel keeps its value");
  }

  // The value a specialization info gives a constant; empty when it has none
  template<typename T>
  std::optional<T> constantOf(const vk::SpecializationInfo& info,
                              const uint32_t id)
  {
    for (uint32_t i = 0; i < info.mapEntryCount; ++i)
    {
      const vk::SpecializationMapEntry& entry = info.pMapEntries[i];

      if (entry.constantID == id && entry.size == sizeof(T) && entry.offset + sizeof(T) <= info.dataSize)
      {
        T value;
        std::memcpy(&value, static_cast<const std::byte*>(info.pData) + entry.offset, sizeof(T));
        return value;
      }
    }

    return std::nullopt;
  }

  void testSpecialization()
  {
    const vke::LightingSpecialization display(nullptr, LightingSpace::display);
    const vke::LightingSpecialization linear(nullptr, LightingSpace::linear);

    check(constantOf<vk::Bool32>(*display.get(), 16) == vk::False, "constant 16 is off in the display space");
    check(constantOf<vk::Bool32>(*linear.get(), 16) == vk::True, "constant 16 is on in the linear space");
    check(!constantOf<vk::Bool32>(*linear.get(), 0), "no other constant is set");

    const std::array<uint32_t, 2> values { 7, 9 };
    const std::array entries {
      vk::SpecializationMapEntry { .constantID = 0, .offset = 0, .size = sizeof(uint32_t) },
      vk::SpecializationMapEntry { .constantID = 3, .offset = sizeof(uint32_t), .size = sizeof(uint32_t) }
    };
    const vk::SpecializationInfo base {
      .mapEntryCount = static_cast<uint32_t>(entries.size()),
      .pMapEntries = entries.data(),
      .dataSize = sizeof(values),
      .pData = values.data()
    };
    const vke::LightingSpecialization merged(&base, LightingSpace::linear);

    check(constantOf<uint32_t>(*merged.get(), 0) == 7u && constantOf<uint32_t>(*merged.get(), 3) == 9u
          && constantOf<vk::Bool32>(*merged.get(), 16) == vk::True, "a stage keeps its own constants beside it");
  }

  // Two lights of half intensity on one spot show the same as one of full intensity
  void testLightsAddUp()
  {
    const glm::vec3 surface = vke::linearFromSrgb(glm::vec3(0.8f, 0.6f, 0.4f));
    const glm::vec3 normal(0.0f, 1.0f, 0.0f);
    const glm::vec3 lightDir = glm::normalize(glm::vec3(0.5f, 1.0f, 0.0f));
    const auto lit = [&](const float intensity) {
      return shader::combineLight(glm::vec3(0.0f),
                                  shader::getDiffuseFromDirection(lightDir, intensity, normal, surface),
                                  glm::vec3(0.0f), 1.0f, glm::vec3(1.0f), 1.0f);
    };
    const glm::vec3 full = shader::srgbFromLinear(lit(1.0f));

    check(near(shader::srgbFromLinear(lit(0.5f) + lit(0.5f)), full), "two half lights show as one full light");
    check(!near(shader::srgbFromLinear(lit(0.5f)) + shader::srgbFromLinear(lit(0.5f)), full, 0.05f),
          "adding the lights' encoded values does not");
  }

  std::string readShader(const std::string& name)
  {
    std::ifstream file(std::string(VKE_SHADER_DIR) + "/" + name);
    check(file.good(), name + " opens");

    return { std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>() };
  }

  void testShadersConvert()
  {
    for (const char* name : { "2D/Instance2D.glsl", "Line.vert", "Outline.frag", "dots.vert", "Smoke.vert",
                              "rayTracing/cloud.rchit", "renderObject/Crosses.frag", "renderObject/Curtain.frag",
                              "renderObject/EllipticalDots.frag", "renderObject/NoisyEllipticalDots.frag",
                              "renderObject/Snake.frag" })
    {
      check(readShader(name).find("sceneColor(") != std::string::npos, std::string(name) + " converts its color");
    }

    for (const char* name : { "2D/Ellipse.vert", "2D/Font.vert", "2D/Rect.vert", "2D/Triangle.vert" })
    {
      check(readShader(name).find("fragColor = instanceColor();") != std::string::npos,
            std::string(name) + " takes the converted fill");
    }

    check(readShader("rayTracing/cloud.rchit").find("return mixAsDisplayed(") != std::string::npos,
          "the cloud blends over the sky in display values");
    check(readShader("particles/Particle.vert").find("vec4(sceneColor(color.rgb), color.a)") != std::string::npos,
          "a particle converts the color between its keys");

    for (const char* name : { "post/Tonemap.glsl", "post/GBufferDebug.frag" })
    {
      check(readShader(name).find("displayColor(") != std::string::npos, std::string(name) + " encodes for the display");
    }

    check(readShader("rayTracing/HitShading.glsl").find("lightsInLinearSpace ?") != std::string::npos,
          "the shadow ray's limit goes by the lighting space");
  }

} // namespace

int main()
{
  testKnownValues();
  testRoundTripAndOrder();
  testBrightColors();
  testSceneColor();
  testShaderAgrees();
  testShaderSpaces();
  testSpecialization();
  testLightsAddUp();
  testShadersConvert();

  std::cout << g_checks - g_failures << '/' << g_checks << " checks passed\n";

  return g_failures == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
