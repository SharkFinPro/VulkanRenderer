// Headless checks of the lighting space: utilities/LightingSpace.h, its mirror in shaders/common/SrgbTransfer.glsl,
// compiled as C++, and that the shaders convert their colors. No engine, no GPU: ctest runs this.
#include "utilities/LightingSpace.h"
#include <glm/glm.hpp>
#include <array>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iostream>
#include <iterator>
#include <limits>
#include <string>

namespace shader {

  using namespace glm;

#include "shaders/common/SrgbTransfer.glsl"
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

    check(readShader("common/SceneColor.glsl").find("layout(constant_id = 16)") != std::string::npos,
          "the lighting space is specialization constant 16");
  }

} // namespace

int main()
{
  testKnownValues();
  testRoundTripAndOrder();
  testBrightColors();
  testSceneColor();
  testShaderAgrees();
  testLightsAddUp();
  testShadersConvert();

  std::cout << g_checks - g_failures << '/' << g_checks << " checks passed\n";

  return g_failures == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
