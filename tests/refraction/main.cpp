// Headless checks of how glass bends traced rays: Refraction.glsl compiled as C++, and the parts of object.rchit and
// RayQueryShading.glsl that let a ray leave the glass. No engine, no GPU: ctest runs this.
#include <glm/glm.hpp>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>

namespace shader {

  using namespace glm;

#include "Refraction.glsl"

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

  bool near(const float a,
            const float b,
            const float tolerance = 1.0e-4f)
  {
    return std::fabs(a - b) <= tolerance;
  }

  bool near(const glm::vec3 a,
            const glm::vec3 b)
  {
    return glm::length(a - b) <= 1.0e-4f;
  }

  bool isUnit(const glm::vec3 v)
  {
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z) && near(glm::length(v), 1.0f);
  }

  // Downward in the xy plane, at angle from the -y axis
  glm::vec3 incoming(const float degrees)
  {
    const float radians = glm::radians(degrees);

    return { std::sin(radians), -std::cos(radians), 0.0f };
  }

  // A slab between y = 0 and y = -thickness. The shader hands the outward normal of the bottom face over flipped.
  void checkSlab(const float degrees,
                 const float ior)
  {
    constexpr float thickness = 0.8f;
    const std::string name = "slab at " + std::to_string(degrees) + " degrees, index " + std::to_string(ior);
    const glm::vec3 up { 0.0f, 1.0f, 0.0f };
    const glm::vec3 direction = incoming(degrees);

    const auto entry = shader::bendAtSurface(direction, up, ior, true);
    check(entry.insideGlass, name + ": the entering ray is inside");

    const float distance = thickness / -entry.direction.y;
    const glm::vec3 exitPoint = distance * entry.direction;

    const auto exit = shader::bendAtSurface(entry.direction, up, ior, false);
    check(!exit.insideGlass, name + ": the leaving ray is outside");
    check(near(exit.direction, direction), name + ": it leaves parallel to how it entered");

    // The distance between the lines the ray follows before and after
    const float incident = glm::radians(degrees);
    const float refracted = std::asin(std::sin(incident) / ior);
    const float shift = thickness * std::sin(incident - refracted) / std::cos(refracted);
    const float measured = glm::length(glm::cross(exitPoint, direction));

    check(near(measured, shift), name + ": shifted sideways by the analytic amount");
  }

  void checkSlabs()
  {
    for (const float degrees : { 0.0f, 10.0f, 30.0f, 45.0f, 60.0f, 80.0f })
    {
      for (const float ior : { 1.1f, 1.33f, 1.5f, 2.4f })
      {
        checkSlab(degrees, ior);
      }
    }
  }

  void checkSnell()
  {
    const glm::vec3 up { 0.0f, 1.0f, 0.0f };

    for (const float degrees : { 5.0f, 20.0f, 35.0f })
    {
      const float sine = std::sin(glm::radians(degrees));
      const auto entry = shader::bendAtSurface(incoming(degrees), up, 1.5f, true);
      const auto exit = shader::bendAtSurface(incoming(degrees), up, 1.5f, false);

      check(near(entry.direction.x, sine / 1.5f), "Snell's law entering at " + std::to_string(degrees));
      check(near(exit.direction.x, sine * 1.5f), "Snell's law leaving at " + std::to_string(degrees));
    }

    check(near(shader::bendAtSurface(incoming(30.0f), -up, 1.5f, true).direction.x, 1.0f / 3.0f),
          "a normal on the far side of the ray is turned to face it");
  }

  void checkTotalReflection()
  {
    const glm::vec3 up { 0.0f, 1.0f, 0.0f };
    // asin(1 / 1.5) is 41.81 degrees
    for (const float degrees : { 0.0f, 20.0f, 41.0f, 41.7f })
    {
      const auto bend = shader::bendAtSurface(incoming(degrees), up, 1.5f, false);
      check(bend.direction.y < 0.0f && !bend.insideGlass, "refracts out below the critical angle " + std::to_string(degrees));
    }

    for (const float degrees : { 41.9f, 45.0f, 70.0f, 89.0f })
    {
      const glm::vec3 direction = incoming(degrees);
      const auto bend = shader::bendAtSurface(direction, up, 1.5f, false);
      check(bend.insideGlass && near(bend.direction, { direction.x, -direction.y, 0.0f }),
            "reflects back inside past the critical angle " + std::to_string(degrees));
      check(shader::bendAtSurface(direction, up, 1.5f, true).insideGlass,
            "never reflects entering a denser medium " + std::to_string(degrees));
    }

    // A lighter object, such as a bubble, reflects on the way in and the ray stays outside
    const auto bubble = shader::bendAtSurface(incoming(60.0f), up, 0.7f, true);
    check(!bubble.insideGlass && bubble.direction.y > 0.0f, "a total reflection on entry stays outside");
  }

  // Distance along a ray inside (or heading into) the unit sphere to the far intersection
  float farHit(const glm::vec3 origin,
               const glm::vec3 direction)
  {
    const float b = glm::dot(origin, direction);

    return -b + std::sqrt(b * b - glm::dot(origin, origin) + 1.0f);
  }

  // Rays parallel to the x axis through a ball of index 1.5 cross the axis 1.5 radii behind its center
  void checkSphere(const float height)
  {
    const std::string name = "ball ray at height " + std::to_string(height);
    const glm::vec3 direction { 1.0f, 0.0f, 0.0f };
    const glm::vec3 entryPoint { -std::sqrt(1.0f - height * height), height, 0.0f };

    const auto entry = shader::bendAtSurface(direction, entryPoint, 1.5f, true);
    const glm::vec3 exitPoint = entryPoint + farHit(entryPoint, entry.direction) * entry.direction;
    const auto exit = shader::bendAtSurface(entry.direction, -exitPoint, 1.5f, false);

    check(!exit.insideGlass && exit.direction.y < 0.0f, name + ": leaves heading down");

    const float crossing = exitPoint.x - exitPoint.y * exit.direction.x / exit.direction.y;
    check(crossing > 1.0f && crossing <= 1.5f + 1.0e-3f, name + ": crosses the axis behind the ball");

    if (height < 0.1f)
    {
      check(near(crossing, 1.5f, 0.01f), name + ": crosses at the focal distance");
    }
  }

  void checkLimits()
  {
    const glm::vec3 up { 0.0f, 1.0f, 0.0f };

    for (const float degrees : { 0.0f, 89.999f, 90.0f })
    {
      for (const bool entering : { true, false })
      {
        check(isUnit(shader::bendAtSurface(incoming(degrees), up, 1.5f, entering).direction),
              "a unit direction at " + std::to_string(degrees));
      }
    }

    for (const float ior : { 0.0f, -1.5f })
    {
      const auto bend = shader::bendAtSurface(incoming(30.0f), up, ior, true);
      check(near(bend.direction, incoming(30.0f)), "an index of 0 or less bends nothing");
    }

  }

  void checkOrigins()
  {
    const glm::vec3 up { 0.0f, 1.0f, 0.0f };
    const auto entering = shader::bendAtSurface(incoming(30.0f), up, 1.5f, true);
    const auto leaving = shader::bendAtSurface(incoming(30.0f), up, 1.5f, false);
    const auto reflected = shader::bendAtSurface(incoming(60.0f), up, 1.5f, false);

    // The surface is the plane y = 0
    const float inside = shader::glassRayOrigin(glm::vec3(0.0f), incoming(30.0f), entering).y;
    check(inside < 0.0f && inside > -0.005f, "an entering ray starts past the surface, near enough for a thin pane");
    check(shader::glassRayOrigin(glm::vec3(0.0f), incoming(30.0f), leaving).y > 0.0f,
          "a leaving ray starts before the surface, so it hits what touches the glass");
    check(shader::glassRayOrigin(glm::vec3(0.0f), incoming(60.0f), reflected).y > 0.0f,
          "a ray reflected inside starts off the surface, on the side it came from");

    // A smooth normal can bend a leaving ray slightly back into the glass
    const shader::Bend skimming { glm::normalize(glm::vec3(1.0f, 0.01f, 0.0f)), false };
    check(shader::glassRayOrigin(glm::vec3(0.0f), incoming(41.0f), skimming).y > 0.0f,
          "a leaving ray that skims the glass does not start outside, where it would enter again");
  }

  std::string readFile(const char* path)
  {
    std::ifstream file(path);
    std::ostringstream text;
    text << file.rdbuf();

    return text.str();
  }

  bool contains(const std::string& text,
                const std::string& part)
  {
    return text.find(part) != std::string::npos;
  }

  // The GPU side cannot run here, so these read the hit shader
  void checkHitShader()
  {
    const std::string text = readFile(VKE_OBJECT_RCHIT);
    const size_t main = text.find("void main()");
    check(main != std::string::npos, "object.rchit is readable");

    if (main == std::string::npos)
    {
      return;
    }

    const std::string body = text.substr(main);

    check(contains(text, "bend.insideGlass ? gl_RayFlagsNoneEXT : gl_RayFlagsCullBackFacingTrianglesEXT"),
          "a ray that goes on inside glass does not cull back faces");
    check(contains(text, "glassRayOrigin(position, gl_WorldRayDirectionEXT, bend),"),
          "the ray going on starts where Refraction.glsl says");
    check(!contains(body, "info.refractivity > 0.0 &&"), "glass hit at the recursion limit still shows the sky");
    check(contains(body, "info.indexOfRefraction, true)"), "the entering ray is bent and traced");
    check(contains(body, "isTouched(depth, fragPos, "),
          "a surface touching the glass is looked for where a ray leaves");
    check(contains(body, "fragNormal = -fragNormal;"), "a back face is shaded as its other side");
    check(contains(body, "!sheet && info.refractivity > 0.0"), "a two-sided sheet is not the inside of glass");
    check(contains(body, "passSheet(gl_WorldRayDirectionEXT, insideGlass)"), "a ray passes a sheet unbent");

    const size_t leaving = body.find("info.indexOfRefraction, false)");
    check(leaving != std::string::npos && leaving < body.find("popLight("),
          "a ray leaving the glass is traced on before any light is shaded");
  }

  // A two-sided sheet bends nothing, keeps the ray in whatever it was in, and is left behind
  void checkSheet()
  {
    const glm::vec3 direction = glm::normalize(glm::vec3(1.0f, -1.0f, 0.5f));
    const glm::vec3 position(1.0f, 2.0f, 3.0f);

    for (const bool inside : { false, true })
    {
      const shader::Bend bend = shader::passSheet(direction, inside);
      check(glm::length(bend.direction - direction) == 0.0f, "a sheet does not bend the ray");
      check(bend.insideGlass == inside, "a sheet keeps the ray inside or outside");
    }

    check(glm::dot(shader::sheetRayOrigin(position, direction) - position, direction) > 0.0f, "the ray starts past the sheet");
  }

  // The same for the ray query shading, which follows the rays in a loop
  void checkRayQueryShader()
  {
    const auto directory = std::filesystem::path(VKE_OBJECT_RCHIT).parent_path();
    const std::string text = readFile((directory / "RayQueryShading.glsl").string().c_str());

    check(contains(text, "hasGlass && insideGlass ? gl_RayFlagsNoneEXT : gl_RayFlagsCullBackFacingTrianglesEXT"),
          "compute: a ray that goes on inside glass does not cull back faces");
    check(contains(text, "PathRay(bendOrigin, bend.direction, 0.0"),
          "compute: the ray going on starts where Refraction.glsl says");
    check(contains(text, "color += bendWeight * skyColor(bend.direction);"),
          "compute: glass hit at the recursion limit still shows the sky");
    check(contains(text, "indexOfRefraction, true)"), "compute: the entering ray is bent and traced");
    check(contains(text, "isTouched(level, hit.position, rayDirection,"),
          "compute: a surface touching the glass is looked for where a ray leaves");
    check(contains(text, "surface.normal = -surface.normal;"), "compute: a back face is shaded as its other side");
    check(contains(text, "hasGlass && !sheet && refractivity > 0.0"), "compute: a sheet is not the inside of glass");
    check(contains(text, "passSheet(rayDirection, insideGlass)"), "compute: a ray passes a sheet unbent");

    const size_t leaving = text.find("indexOfRefraction, false)");
    check(leaving != std::string::npos && leaving < text.find("shadeAllLights(surface);"),
          "compute: a ray leaving the glass is queued before any light is shaded");
  }

} // namespace

int main()
{
  checkSlabs();
  checkSnell();
  checkTotalReflection();

  for (const float height : { 0.05f, 0.3f, 0.6f, 0.8f })
  {
    checkSphere(height);
  }

  checkLimits();
  checkOrigins();
  checkSheet();
  checkHitShader();
  checkRayQueryShader();

  std::cout << g_checks - g_failures << '/' << g_checks << " refraction checks passed\n";

  return g_failures == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
