// Headless checks of the curtains' normals: the shader's own wave compiled as C++, its normal against central
// differences of it, and both fragment shaders giving every light that normal moved to world space by the object's
// normal matrix. No engine, no GPU: ctest runs this.
#include <glm/common.hpp>
#include <glm/geometric.hpp>
#include <glm/trigonometric.hpp>
#include <glm/vec3.hpp>
#include <cmath>
#include <fstream>
#include <iostream>
#include <regex>
#include <sstream>
#include <string>

namespace shader {
  using namespace glm;
#include "shaders/common/CurtainWave.glsl"
} // namespace shader

namespace {

  int g_failures = 0;

  void check(const bool condition,
             const std::string& name)
  {
    if (!condition)
    {
      ++g_failures;
      std::cout << "FAIL: " << name << '\n';
    }
  }

  // A central difference's step: a binary fraction, so the offset positions are exact
  constexpr float STEP = 1.0f / 1024.0f;

  // Between the two normals: the differences' own error stays below 1e-3 for the values here
  constexpr float TOLERANCE = 2e-3f;

  glm::vec3 differenceNormal(const glm::vec3& p,
                             const float amplitude,
                             const float period)
  {
    const glm::vec3 x(STEP, 0.0f, 0.0f);
    const glm::vec3 y(0.0f, STEP, 0.0f);

    const float dzdx = (shader::curtainWave(p + x, amplitude, period) - shader::curtainWave(p - x, amplitude, period))
                       / (2.0f * STEP);
    const float dzdy = (shader::curtainWave(p + y, amplitude, period) - shader::curtainWave(p - y, amplitude, period))
                       / (2.0f * STEP);

    return glm::normalize(glm::vec3(-dzdx, -dzdy, 1.0f));
  }

  // Over a grid of the curtain model, whose x and y span [-5, 5]
  void checkWave(const float amplitude,
                 const float period)
  {
    float worstNormal = 0.0f;
    float worstHeight = 0.0f;

    for (int column = 0; column <= 32; ++column)
    {
      for (int row = 0; row <= 8; ++row)
      {
        const glm::vec3 p(-5.0f + 0.3125f * static_cast<float>(column), -5.0f + 1.25f * static_cast<float>(row), 0.0f);
        const float height = amplitude * (5.0f - p.y) * std::sin(2.0f * 3.14f * p.x * period);

        worstHeight = std::fmax(worstHeight, std::fabs(shader::curtainWave(p, amplitude, period) - height));
        worstNormal = std::fmax(worstNormal, glm::distance(shader::curtainNormal(p, amplitude, period),
                                                           differenceNormal(p, amplitude, period)));
      }
    }

    const std::string at = " at amplitude " + std::to_string(amplitude) + ", period " + std::to_string(period);

    check(worstHeight < 1e-5f, "the wave keeps its shape" + at);
    check(worstNormal < TOLERANCE, "the normal is the wave's, off by " + std::to_string(worstNormal) + at);
  }

  std::string readShader(const std::string& path)
  {
    std::ifstream file(path);
    std::stringstream contents;
    contents << file.rdbuf();

    check(file.good(), "can read " + path);

    return std::regex_replace(contents.str(), std::regex(R"(//[^\n]*)"), "");
  }

  // The variable holding the normal in world space, or empty when the shader makes none
  std::string worldNormalName(const std::string& source)
  {
    static const std::regex transform(
      R"((\w+)\s*=\s*(?:normalize\s*\(\s*)?mat3\s*\(\s*objects\[fragObject\]\.normalMatrix\s*\)\s*\*)");
    std::smatch match;

    return std::regex_search(source, match, transform) ? match[1].str() : std::string();
  }

  void checkShader(const std::string& path)
  {
    const std::string source = readShader(path);
    const std::string normal = worldNormalName(source);

    check(!normal.empty(), path + ": the normal goes through objects[fragObject].normalMatrix");

    // Light, color, then the normal
    static const std::regex call(R"((\w+LightAffect)\s*\(\s*[^,]+,\s*\w+\s*,\s*(\w+)\s*,)");
    int calls = 0;

    for (auto it = std::sregex_iterator(source.begin(), source.end(), call); it != std::sregex_iterator(); ++it)
    {
      ++calls;
      check((*it)[2].str() == normal, path + ": " + (*it)[1].str() + " is given " + (*it)[2].str());
    }

    check(calls == 3, path + ": one call for each of point, spot and directional lights");
  }

} // namespace

int main()
{
  for (const float period : { 0.5f, 1.0f, 2.0f, 3.7f })
  {
    for (const float amplitude : { 0.001f, 0.1f, 1.0f })
    {
      checkWave(amplitude, period);
    }
  }

  check(readShader(VKE_CURTAIN_VERT).find("curtainNormal(pos, pc.amplitude, pc.period)") != std::string::npos,
        "Curtain.vert takes the normal from CurtainWave.glsl");
  check(readShader(VKE_CURTAIN_DISPLACEMENT_GLSL).find("curtainWave(position, pc.amplitude, pc.period)")
          != std::string::npos,
        "the displacement is CurtainWave.glsl's wave");

  checkShader(VKE_CURTAIN_FRAG);
  checkShader(VKE_BUMPY_CURTAIN_FRAG);

  std::cout << (g_failures == 0 ? "curtainNormals passed\n" : "curtainNormals failed\n");

  return g_failures == 0 ? 0 : 1;
}
