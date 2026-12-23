// Headless checks of the cloud march (CloudMarch.glsl, compiled here as C++) and of how the cloud shaders trace past a
// cloud. No engine, no GPU: ctest runs this.
#include <glm/common.hpp>
#include <glm/geometric.hpp>
#include <glm/vec2.hpp>
#include <glm/vec3.hpp>
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <iterator>
#include <string>

namespace shader {

  using namespace glm;

  std::function<float(vec3)> g_density;

  float cloudDensityAt(const vec3 position)
  {
    return g_density(position);
  }

#include "../../source/shaders/rayTracing/CloudMarch.glsl"

} // namespace shader

namespace {

  using glm::vec2;
  using glm::vec3;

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

  bool close(const float a,
             const float b,
             const float tolerance = 1.0e-5f)
  {
    return std::fabs(a - b) <= tolerance;
  }

  // A ray through the box from outside it, long enough in t for more than the fewest steps
  const vec3 g_origin(-9.0f, -2.0f, -3.5f);
  const vec3 g_direction = glm::normalize(vec3(9.0f, 2.3f, 3.2f));

  float varyingDensity(const vec3 p)
  {
    return 0.5f + 0.4f * std::sin(7.0f * p.x) * std::cos(5.0f * p.y + 3.0f * p.z);
  }

  float density(const vec3 origin,
                const vec2 box,
                const float from,
                const float to)
  {
    return shader::cloudOpticalDensity(origin, g_direction, box, from, to, shader::cloudStepCount(box.y - box.x));
  }

  void checkInterval()
  {
    const vec2 outside = shader::cloudBoxInterval(vec3(0.0f, 0.0f, -3.0f), vec3(0.0f, 0.0f, 1.0f));
    check(close(outside.x, 2.0f) && close(outside.y, 4.0f), "the interval from outside");

    const vec2 inside = shader::cloudBoxInterval(vec3(0.0f), vec3(0.0f, 0.0f, 1.0f));
    check(close(inside.x, -1.0f) && close(inside.y, 1.0f), "the interval from inside starts behind the origin");

    const vec2 missed = shader::cloudBoxInterval(vec3(3.0f, 0.0f, -3.0f), vec3(0.0f, 0.0f, 1.0f));
    check(missed.x > missed.y, "a ray beside the box misses it");

    for (int axis = 0; axis < 3; axis++)
    {
      vec3 direction(0.0f);
      direction[axis] = -1.0f;

      vec3 origin(0.0f);
      origin[axis] = 3.0f;
      origin[(axis + 1) % 3] = 1.0f; // on a face, where 0 * infinity would give NaN

      const vec2 box = shader::cloudBoxInterval(origin, direction);
      check(!std::isnan(box.x) && !std::isnan(box.y), "a ray along a face has no NaN");

      origin[(axis + 1) % 3] = 0.0f;
      const vec2 centered = shader::cloudBoxInterval(origin, direction);
      check(close(centered.x, 2.0f) && close(centered.y, 4.0f), "an axis aligned ray has its interval");
    }
  }

  void checkStepsAndColor()
  {
    check(shader::cloudStepCount(0.1f) == 16, "a short chord takes the fewest steps");
    check(shader::cloudStepCount(5.05f) == 50, "a step every 0.1");
    check(shader::cloudStepCount(1000.0f) == 150, "a long chord takes the most steps");
    check(close(shader::cloudAlpha(0.2f), 0.6f) && close(shader::cloudAlpha(2.0f), 1.0f), "alpha");
    check(close(shader::cloudBrightness(0.5f), 0.75f), "brightness");
  }

  void checkCut()
  {
    shader::g_density = [](const vec3) { return 0.8f; };
    const vec2 box = shader::cloudBoxInterval(g_origin, g_direction);
    const float middle = 0.5f * (box.x + box.y);

    check(close(density(g_origin, box, box.x, box.y), 0.8f), "a constant density averages to itself");
    check(close(density(g_origin, box, box.x, middle), 0.4f), "a solid at the middle leaves half the density");
    check(density(g_origin, box, middle, middle) == 0.0f, "an empty range gives nothing");
    check(density(g_origin, box, middle, box.x) == 0.0f, "a surface before the range gives nothing");

    // Nothing before the plane x = 0.5 of the box; the solid stands at x = 0
    shader::g_density = [](const vec3 p) { return p.x > 0.5f ? 1.0f : 0.0f; };
    const float solid = -g_origin.x / g_direction.x;

    check(density(g_origin, box, box.x, box.y) > 0.0f, "the density behind the solid shows without it");
    check(density(g_origin, box, box.x, solid) == 0.0f, "the density behind a solid adds nothing");
  }

  // Moves one end of the range across the chord in steps far finer than the march's: the result changes by no more
  // than the length added or removed
  void checkContinuity(const bool moveEnd)
  {
    shader::g_density = varyingDensity;
    const vec2 box = shader::cloudBoxInterval(g_origin, g_direction);
    const float chord = box.y - box.x;
    constexpr int parts = 4000;
    const float allowed = 0.9f / static_cast<float>(parts) + 1.0e-5f;

    float previous = moveEnd ? 0.0f : density(g_origin, box, box.x, box.y);
    bool smooth = true;
    bool monotone = true;

    for (int i = 1; i <= parts; i++)
    {
      const float t = box.x + chord * static_cast<float>(i) / static_cast<float>(parts);
      const float value = moveEnd ? density(g_origin, box, box.x, t) : density(g_origin, box, t, box.y);
      const float change = moveEnd ? value - previous : previous - value;

      smooth = smooth && std::fabs(change) <= allowed;
      monotone = monotone && change >= -1.0e-6f;
      previous = value;
    }

    const std::string end = moveEnd ? "the far end" : "the near end";
    check(smooth, "moving " + end + " makes no jump");
    check(monotone, "moving " + end + " is monotone");
  }

  // The loop the march replaces: the average of the samples at the start of each step
  void checkUnobstructed()
  {
    shader::g_density = varyingDensity;
    const vec2 box = shader::cloudBoxInterval(g_origin, g_direction);
    const int steps = shader::cloudStepCount(box.y - box.x);

    float plain = 0.0f;

    for (int i = 0; i < steps; i++)
    {
      const float t = box.x + (box.y - box.x) / static_cast<float>(steps) * static_cast<float>(i);
      plain += varyingDensity(g_origin + g_direction * t) / static_cast<float>(steps);
    }

    check(close(density(g_origin, box, box.x, box.y), plain), "an unobstructed ray is the plain average");
  }

  void checkFromInside()
  {
    shader::g_density = varyingDensity;
    const vec2 box = shader::cloudBoxInterval(g_origin, g_direction);

    for (const float part : { 0.13f, 0.5f, 0.871f })
    {
      const float advance = box.x + (box.y - box.x) * part;
      const vec3 origin = g_origin + g_direction * advance;
      const vec2 inner = shader::cloudBoxInterval(origin, g_direction);

      check(close(density(origin, inner, 0.0f, inner.y), density(g_origin, box, advance, box.y), 1.0e-4f),
            "a ray from inside equals the outside ray cut there, at " + std::to_string(part));
    }
  }

  std::string readShader(const std::string& name)
  {
    std::ifstream file(std::filesystem::path(VKE_RAY_TRACING_SHADERS) / name);

    return { std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>() };
  }

  bool contains(const std::string& text,
                const std::string& part)
  {
    return text.find(part) != std::string::npos;
  }

  void checkShaders()
  {
    const std::string hit = readShader("cloud.rchit");
    const std::string intersection = readShader("cloud.rint");

    check(!hit.empty() && !intersection.empty(), "the cloud shaders are readable");
    check(contains(hit, "gl_RayFlagsSkipAABBEXT"), "the ray behind the cloud skips it");
    check(!contains(hit, "cloudHit.exit") && contains(hit, "gl_WorldRayOriginEXT,"),
          "the ray behind the cloud starts at the ray's own origin");
    check(contains(hit, "min(box.y, rayLength)") && !contains(hit, "= gl_RayTmaxEXT"),
          "the cloud is split where its ray ends");
    check(!contains(intersection, "for (") && !contains(intersection, "while ("),
          "the intersection shader only finds the box");
  }

} // namespace

int main()
{
  checkInterval();
  checkStepsAndColor();
  checkCut();
  checkContinuity(true);
  checkContinuity(false);
  checkUnobstructed();
  checkFromInside();
  checkShaders();

  std::cout << g_checks - g_failures << '/' << g_checks << " cloud march checks passed\n";

  return g_failures == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
