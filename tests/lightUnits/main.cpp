// Headless checks of the light units (LightUnits.h): the shader's Phong diffuse and ambient equal a Lambert lobe fed the
// irradiance of shaders/common/LightUnits.glsl (both files compiled as C++), diffuseForBrightness undoes the range
// attenuation and refuses what it cannot answer, and the design note's sample values are what it returns. No engine, no
// GPU: ctest runs this.
#include "components/lighting/lights/LightUnits.h"
#include <glm/glm.hpp>
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <limits>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace shader {

  using namespace glm;

#include "shaders/common/LightShading.glsl"
#include "shaders/common/LightUnits.glsl"

} // namespace shader

namespace {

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

  bool nearly(const float a,
              const float b,
              const float relative = 1e-5f)
  {
    return std::fabs(a - b) <= relative * std::max(std::fabs(a), std::fabs(b)) + 1e-7f;
  }

  bool nearly(const glm::vec3& a,
              const glm::vec3& b)
  {
    return nearly(a.x, b.x) && nearly(a.y, b.y) && nearly(a.z, b.z);
  }

  const glm::vec3 s_albedo(0.8f, 0.6f, 0.4f);
  const glm::vec3 s_color(1.0f, 0.5f, 0.25f);
  const glm::vec3 s_normal(0.0f, 1.0f, 0.0f);

  // A Lambert lobe lit by the irradiance the units give, cosine apart
  glm::vec3 lambert(const float intensity,
                    const float attenuation,
                    const float cosine)
  {
    return s_albedo / shader::LIGHT_IRRADIANCE_PER_INTENSITY
      * shader::lightIrradiance(intensity, s_color, attenuation) * cosine;
  }

  void testLambertMatchesPhong()
  {
    check(shader::LIGHT_IRRADIANCE_PER_INTENSITY == vke::s_lightIrradiancePerIntensity,
          "the shader and C++ constants are one value");

    const glm::vec3 none(0.0f);

    for (const float x : { 0.0f, 0.5f, 2.0f, 10.0f })
    {
      const glm::vec3 toLight = glm::normalize(glm::vec3(x, 1.0f, 0.3f * x));
      const float cosine = glm::dot(s_normal, toLight);

      for (const float attenuation : { 1.0f, 0.25f })
      {
        const glm::vec3 diffuse = shader::getDiffuseFromDirection(toLight, 2.5f, s_normal, s_albedo);
        const glm::vec3 phong = shader::combineLight(none, diffuse, none, 1.0f, s_color, attenuation);

        check(nearly(phong, lambert(2.5f, attenuation, cosine)), "a Lambert lobe matches the Phong diffuse");
      }
    }

    check(nearly(shader::ambientLight(0.2f, s_albedo, s_color, 0.5f), lambert(0.2f, 0.5f, 1.0f)),
          "ambient converts as diffuse does, without the cosine");
  }

  void testHelper()
  {
    for (const float range : { 0.0f, 0.5f, 3.0f, 10.0f, 40.0f, 1000.0f })
    {
      for (const float fraction : { 0.0f, 0.1f, 0.5f, 0.9f, 0.99f })
      {
        const float distance = fraction * (range > 0.0f ? range : 500.0f);
        const float diffuse = vke::diffuseForBrightness(0.8f, distance, range);

        check(nearly(diffuse * vke::lightAttenuation(range, distance), 0.8f),
              "the attenuation gives the brightness back");
      }
    }

    check(vke::diffuseForBrightness(0.7f, 25.0f, 0.0f) == 0.7f, "without a range the diffuse is the brightness");
    check(vke::diffuseForBrightness(0.7f, 0.0f, 10.0f) == 0.7f, "and at the light");
    check(vke::diffuseForBrightness(0.0f, 5.0f, 10.0f) == 0.0f, "no brightness takes no diffuse");

    // A point light given that diffuse lights a facing surface as a directional light of the brightness does
    const glm::vec3 none(0.0f);
    const float diffuse = vke::diffuseForBrightness(0.6f, 7.0f, 40.0f);
    const glm::vec3 point = shader::combineLight(
      none, shader::getDiffuseFromDirection(s_normal, diffuse, s_normal, s_albedo), none, 1.0f, s_color,
      vke::lightAttenuation(40.0f, 7.0f));
    const glm::vec3 sun = shader::combineLight(
      none, shader::getDiffuseFromDirection(s_normal, 0.6f, s_normal, s_albedo), none, 1.0f, s_color, 1.0f);

    check(nearly(point, sun), "a ranged point light matches the directional light of that strength");
  }

  bool refuses(const float brightness,
               const float distance,
               const float range)
  {
    try
    {
      static_cast<void>(vke::diffuseForBrightness(brightness, distance, range));
    }
    catch (const std::invalid_argument&)
    {
      return true;
    }

    return false;
  }

  void testRefusals()
  {
    constexpr float nan = std::numeric_limits<float>::quiet_NaN();
    constexpr float infinity = std::numeric_limits<float>::infinity();

    check(refuses(nan, 1.0f, 10.0f) && refuses(infinity, 1.0f, 10.0f) && refuses(-1.0f, 1.0f, 10.0f),
          "a brightness that is not finite or is negative");
    check(refuses(1.0f, nan, 10.0f) && refuses(1.0f, infinity, 0.0f) && refuses(1.0f, -1.0f, 10.0f),
          "a distance that is not finite or is negative");
    check(refuses(1.0f, 1.0f, nan) && refuses(1.0f, 1.0f, infinity) && refuses(1.0f, 1.0f, -10.0f),
          "a range that is not finite or is negative");
    check(refuses(1.0f, 0.0f, vke::s_lightShadowNearPlane), "a range setRange refuses");
    check(refuses(1.0f, 10.0f, 10.0f) && refuses(1.0f, 11.0f, 10.0f) && refuses(0.0f, 10.0f, 10.0f),
          "a distance at or beyond the range");
    check(refuses(std::numeric_limits<float>::max(), 5.0f, 10.0f), "a diffuse past what a float holds");
  }

  // The cells of a markdown table row, trimmed
  std::vector<std::string> cells(const std::string& row)
  {
    std::vector<std::string> result;
    std::istringstream stream(row.substr(1));

    for (std::string cell; std::getline(stream, cell, '|');)
    {
      const size_t first = cell.find_first_not_of(" \r");

      if (first != std::string::npos)
      {
        result.push_back(cell.substr(first, cell.find_last_not_of(" \r") - first + 1));
      }
    }

    return result;
  }

  // The lines of the table after the marker comment
  std::vector<std::string> sampleTable()
  {
    std::ifstream file(VKE_LIGHTING_NOTE);
    std::vector<std::string> rows;
    bool marked = false;

    for (std::string line; std::getline(file, line);)
    {
      marked = marked || line.find("light-units samples") != std::string::npos;

      if (marked && line.starts_with("|"))
      {
        rows.push_back(line);
      }
      else if (!rows.empty())
      {
        break;
      }
    }

    return rows;
  }

  // A cell holds the diffuse for a brightness of 1, to the digits written, or "-" where there is none
  void checkSample(const std::string& cell,
                   const float distance,
                   const float range)
  {
    const std::string name = "sample at distance " + std::to_string(distance) + ", range " + std::to_string(range);

    if (cell == "-")
    {
      check(refuses(1.0f, distance, range), name);
      return;
    }

    const size_t point = cell.find('.');
    const size_t decimals = point == std::string::npos ? 0 : cell.size() - point - 1;
    const float half = 0.5f * std::pow(10.0f, -static_cast<float>(decimals));

    check(!refuses(1.0f, distance, range)
          && std::fabs(std::stof(cell) - vke::diffuseForBrightness(1.0f, distance, range)) <= half * 1.001f, name);
  }

  // The header names the ranges ("Range 40", "No range"), the first column the distances
  void testSampleTable()
  {
    const std::vector<std::string> rows = sampleTable();
    check(rows.size() >= 8, "the design note holds the sample table");

    if (rows.size() < 3)
    {
      return;
    }

    const std::vector<std::string> header = cells(rows[0]);

    for (size_t row = 2; row < rows.size(); ++row)
    {
      const std::vector<std::string> values = cells(rows[row]);
      check(values.size() == header.size(), "a sample row has a cell per range");

      for (size_t column = 1; column < std::min(values.size(), header.size()); ++column)
      {
        const float range = header[column] == "No range" ? 0.0f : std::stof(header[column].substr(6));

        checkSample(values[column], std::stof(values[0]), range);
      }
    }
  }

} // namespace

int main()
{
  testLambertMatchesPhong();
  testHelper();
  testRefusals();
  testSampleTable();

  std::cout << g_checks - g_failures << '/' << g_checks << " checks passed\n";

  return g_failures == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
