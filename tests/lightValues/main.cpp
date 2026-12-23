// Headless checks of the light argument checks in LightValues.h. No engine, no GPU: ctest runs this. The setters that
// call them need a device, so they are covered by running a GUI app.
#include "source/components/lighting/lights/LightValues.h"
#include <glm/ext/matrix_clip_space.hpp>
#include <glm/ext/matrix_transform.hpp>
#include <glm/geometric.hpp>
#include <glm/trigonometric.hpp>
#include <glm/mat4x4.hpp>
#include <glm/vec3.hpp>
#include <cmath>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>

namespace {

  int g_checks = 0;
  int g_failures = 0;

  constexpr float s_nan = std::numeric_limits<float>::quiet_NaN();
  constexpr float s_infinity = std::numeric_limits<float>::infinity();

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

  // The message of the std::invalid_argument the call throws, or empty when it throws none
  template <typename Call>
  std::string refusal(const Call& call)
  {
    try
    {
      call();
    }
    catch (const std::invalid_argument& error)
    {
      return error.what();
    }

    return {};
  }

  bool contains(const std::string& text,
                const char* part)
  {
    return text.find(part) != std::string::npos;
  }

  std::string coneRefusal(const float degrees)
  {
    return refusal([degrees] { vke::requireSpotConeAngle(degrees, "Spot::set"); });
  }

  void checkConeLimits()
  {
    for (const float degrees : { vke::s_minSpotConeAngle, 15.0f, 45.0f, vke::s_maxSpotConeAngle })
    {
      check(coneRefusal(degrees).empty(), "cone accepted: " + std::to_string(degrees));
    }

    const float below = std::nextafter(vke::s_minSpotConeAngle, 0.0f);
    const float above = std::nextafter(vke::s_maxSpotConeAngle, 90.0f);

    for (const float degrees : { below, above, 0.0f, -15.0f, 90.0f, 180.0f, s_nan, s_infinity, -s_infinity })
    {
      const std::string message = coneRefusal(degrees);

      check(contains(message, "Spot::set") && contains(message, "0.1") && contains(message, "89.9"),
            "cone refused with function and limits: " + std::to_string(degrees));
    }

    check(contains(coneRefusal(180.0f), "got 180"), "cone message holds the value");
  }

  bool isFinite(const glm::mat4& matrix)
  {
    for (int column = 0; column < 4; ++column)
    {
      for (int row = 0; row < 4; ++row)
      {
        if (!std::isfinite(matrix[column][row]))
        {
          return false;
        }
      }
    }

    return true;
  }

  // Built as SpotLight::getLightViewProjectionMatrix builds it
  void checkProjection()
  {
    constexpr float nearPlane = 0.1f; // Light::s_shadowNearPlane, whose header needs Vulkan
    const float justBeyond = std::nextafter(nearPlane, 1.0f);

    for (const float degrees : { vke::s_minSpotConeAngle, vke::s_maxSpotConeAngle })
    {
      for (const float farPlane : { justBeyond, 1.0f, 1000.0f, 1e6f })
      {
        const glm::mat4 view = glm::lookAt(glm::vec3(1, 2, 3), glm::vec3(1, 2, 4), glm::vec3(0, 1, 0));
        glm::mat4 projection = glm::perspective(glm::radians(degrees * 2.0f), 1.0f, nearPlane, farPlane);
        projection[1][1] *= -1;

        check(isFinite(projection) && isFinite(projection * view) && projection[0][0] > 0.0f,
              "finite projection: " + std::to_string(degrees) + " degrees, far " + std::to_string(farPlane));
      }
    }
  }

  bool isUnitAlong(const glm::vec3& unit,
                   const glm::vec3& direction)
  {
    const glm::dvec3 expected = glm::dvec3(direction) / glm::length(glm::dvec3(direction));

    return std::abs(glm::length(glm::dvec3(unit)) - 1.0) < 1e-6 && glm::length(glm::dvec3(unit) - expected) < 1e-6;
  }

  void checkDirections()
  {
    constexpr float tiny = std::numeric_limits<float>::denorm_min();
    constexpr float huge = std::numeric_limits<float>::max();

    for (const glm::vec3 direction : { glm::vec3(1, 0, 0), glm::vec3(0, -1, 0), glm::vec3(0, -0.5f, 0),
                                       glm::vec3(0, 0, 7), glm::vec3(1, 1, 1), glm::vec3(-3, 4, -12),
                                       glm::vec3(1e-30f, 0, 0), glm::vec3(1e-30f, -1e-30f, 1e-30f),
                                       glm::vec3(1e30f, 0, 0), glm::vec3(-1e30f, 1e30f, 1e30f),
                                       glm::vec3(tiny, tiny, 0), glm::vec3(huge, -huge, huge) })
    {
      const glm::vec3 unit = vke::normalizedLightDirection(direction, "Light::set");

      check(isUnitAlong(unit, direction), "unit and parallel: " + std::to_string(direction.x) + ", " +
                                          std::to_string(direction.y) + ", " + std::to_string(direction.z));
    }

    for (const glm::vec3 direction : { glm::vec3(0.0f), glm::vec3(-0.0f), glm::vec3(s_nan, 0, 1),
                                       glm::vec3(0, s_infinity, 0), glm::vec3(0, 1, -s_infinity) })
    {
      const std::string message = refusal([&direction] {
        static_cast<void>(vke::normalizedLightDirection(direction, "Light::set"));
      });

      check(contains(message, "Light::set"), "direction refused with the function");
    }
  }

  // What a caller that writes back what it reads relies on
  void checkUnitDirectionsStay()
  {
    bool stayed = true;

    for (int x = -8; x <= 8; ++x)
    {
      for (int y = -8; y <= 8; ++y)
      {
        for (int z = 1; z <= 8; ++z)
        {
          const glm::vec3 unit = glm::normalize(glm::vec3(x, y, z));
          const glm::vec3 again = vke::normalizedLightDirection(unit, "Light::set");

          const glm::vec3 other = vke::normalizedLightDirection(glm::vec3(x, y, z), "Light::set");

          stayed = stayed && again == unit && vke::normalizedLightDirection(other, "Light::set") == other;
        }
      }
    }

    check(stayed, "a unit direction comes back bit for bit");
  }

  void checkFinite()
  {
    check(refusal([] { vke::requireFinite(-2.0f, "Light::set", "ambient"); }).empty(), "finite negative accepted");
    check(refusal([] { vke::requireFinite(glm::vec3(-1, 0, 1e30f), "Light::set", "color"); }).empty(),
          "finite vector accepted");

    for (const float value : { s_nan, s_infinity, -s_infinity })
    {
      const std::string message = refusal([value] { vke::requireFinite(value, "Light::set", "ambient"); });

      check(contains(message, "Light::set") && contains(message, "ambient"), "non-finite float refused");

      for (int axis = 0; axis < 3; ++axis)
      {
        glm::vec3 vector(0.0f);
        vector[axis] = value;

        const std::string refused = refusal([&vector] { vke::requireFinite(vector, "Light::set", "color"); });

        check(contains(refused, "Light::set") && contains(refused, "color"), "non-finite vector refused");
      }
    }
  }

}

int main()
{
  checkConeLimits();
  checkProjection();
  checkDirections();
  checkUnitDirectionsStay();
  checkFinite();

  std::cout << g_checks - g_failures << " of " << g_checks << " checks passed\n";

  return g_failures == 0 ? 0 : 1;
}
