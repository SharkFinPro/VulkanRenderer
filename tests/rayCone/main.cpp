// Headless checks of the ray cone the traced hit shaders take texture gradients from: the shader file itself compiled
// as C++, against neighboring pixel rays projected by brute force, and that every hit shader uses it. No engine, no
// GPU: ctest runs this.
#include <glm/glm.hpp>
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <utility>
#include <vector>

namespace shader {

  using namespace glm;

#include "shaders/rayTracing/RayCone.glsl"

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

  bool nearly(const float a,
              const float b,
              const float relative = 1e-4f)
  {
    return std::fabs(a - b) <= relative * std::max(std::fabs(a), std::fabs(b)) + 1e-7f;
  }

  struct Plane {
    vec3 point;
    vec3 normal;
  };

  // A pinhole camera at eye, looking down -z pitched down by pitch radians
  struct Pinhole {
    vec3 eye;
    float pitch;
    float tanHalfFov;
    float height;

    // The unit view space direction through a pixel position, measured from the image center
    [[nodiscard]] vec3 viewDirection(const vec2 pixel) const
    {
      const vec2 offset = pixel * (2.0f * tanHalfFov / height);

      return glm::normalize(vec3(offset.x, offset.y, -1.0f));
    }

    [[nodiscard]] vec3 toWorld(const vec3 direction) const
    {
      const float c = std::cos(pitch);
      const float s = std::sin(pitch);

      return { direction.x, c * direction.y + s * direction.z, -s * direction.y + c * direction.z };
    }

    [[nodiscard]] float spread(const vec2 pixel) const
    {
      return shader::raySpread(1.0f / tanHalfFov, height, -viewDirection(pixel).z);
    }
  };

  float hitDistance(const vec3 origin,
                    const vec3 direction,
                    const Plane& plane)
  {
    return glm::dot(plane.point - origin, plane.normal) / glm::dot(direction, plane.normal);
  }

  // The lengths of the two principal axes of the ellipse that two footprint vectors span, shortest first
  vec2 axisLengths(const vec3 a,
                   const vec3 b)
  {
    const float aa = glm::dot(a, a);
    const float bb = glm::dot(b, b);
    const float ab = glm::dot(a, b);
    const float mean = 0.5f * (aa + bb);
    const float radius = std::sqrt(0.25f * (aa - bb) * (aa - bb) + ab * ab);

    return { std::sqrt(std::max(mean - radius, 0.0f)), std::sqrt(mean + radius) };
  }

  void testWidth()
  {
    check(shader::coneWidthAt(0.0f, 0.01f, 0.0f) == 0.0f, "a camera ray starts with no width");
    check(nearly(shader::coneWidthAt(0.5f, 0.01f, 30.0f), 0.8f), "the width grows by spread per unit distance");
    check(nearly(shader::coneWidthAt(shader::coneWidthAt(0.0f, 0.01f, 7.0f), 0.01f, 5.0f), 0.12f),
          "continuing a ray adds up to one ray of the whole length");
    check(nearly(shader::raySpread(-2.0f, 1000.0f, 0.5f), 0.0005f), "the spread is the pixel's size per unit distance");
  }

  void testHeadOn()
  {
    const vec3 normal(0.0f, 1.0f, 0.0f);
    const vec3 down(0.0f, -1.0f, 0.0f);
    const vec3 across = shader::coneAcrossAxis(down, normal, 0.3f);
    const vec3 along = shader::coneAlongAxis(down, normal, 0.3f);

    check(nearly(glm::length(across), 0.3f) && nearly(glm::length(along), 0.3f), "head on the footprint is a circle");
    check(std::fabs(glm::dot(across, along)) < 1e-6f, "head on the axes are perpendicular");
    check(std::fabs(across.y) < 1e-6f && std::fabs(along.y) < 1e-6f, "head on the axes lie in the plane");
  }

  void testGrazing()
  {
    const vec3 normal = glm::normalize(vec3(0.2f, 1.0f, -0.3f));
    const vec3 tangent = glm::normalize(glm::cross(normal, vec3(0.0f, 0.0f, 1.0f)));

    for (const float cosine : { 0.9f, 0.5f, 0.1f, 0.02f })
    {
      const vec3 direction = tangent * std::sqrt(1.0f - cosine * cosine) - normal * cosine;
      const vec3 across = shader::coneAcrossAxis(direction, normal, 0.2f);
      const vec3 along = shader::coneAlongAxis(direction, normal, 0.2f);
      const std::string at = " at cosine " + std::to_string(cosine);

      check(nearly(glm::length(across), 0.2f), "the short axis is the width" + at);
      check(nearly(glm::length(along), 0.2f / cosine, 1e-3f), "the long axis is width / cos" + at);
      check(std::fabs(glm::dot(across, normal)) < 1e-6f, "the short axis lies in the plane" + at);
      check(std::fabs(glm::dot(along, normal)) < 1e-5f, "the long axis lies in the plane" + at);
      check(std::fabs(glm::dot(across, direction)) < 1e-6f, "the short axis is across the ray" + at);
    }

    const vec3 along = shader::coneAlongAxis(tangent, normal, 0.2f);
    check(nearly(glm::length(along), 20.0f, 1e-3f), "a ray in the plane stays finite");
  }

  // A triangle of a tilted floor. Its texture coordinates are a linear map of the position that stretches and shears, so
  // what a step across it changes them by is known without the shader's math.
  struct Triangle {
    vec3 p0 { -4.0f, -0.4f, -12.0f };
    vec3 p1 { 5.0f, 0.5f, -11.0f };
    vec3 p2 { 0.0f, -0.2f, -30.0f };

    [[nodiscard]] Plane plane() const
    {
      return { p0, glm::normalize(glm::cross(p1 - p0, p2 - p0)) };
    }

    [[nodiscard]] static vec2 uvChange(const vec3 step)
    {
      return { glm::dot(step, vec3(0.7f, 0.1f, 0.2f)), glm::dot(step, vec3(-0.3f, 0.0f, 0.5f)) };
    }
  };

  // The footprint the cone gives at the end of a path, against the one brute force finds: the change of the texture
  // coordinate between the hits of neighboring pixel rays
  void compareFootprints(const Triangle& triangle,
                         const vec3 direction,
                         const float width,
                         const std::pair<vec3, vec3>& pixelSteps,
                         const std::string& name)
  {
    const vec3 edge1 = triangle.p1 - triangle.p0;
    const vec3 edge2 = triangle.p2 - triangle.p0;
    const vec3 normal = triangle.plane().normal;

    const vec3 across = shader::coneAcrossAxis(direction, normal, width);
    const vec3 along = shader::coneAlongAxis(direction, normal, width);
    const vec2 world = axisLengths(across, along);
    const vec2 bruteWorld = axisLengths(pixelSteps.first, pixelSteps.second);

    check(nearly(world.x, bruteWorld.x, 0.04f) && nearly(world.y, bruteWorld.y, 0.04f),
          name + ": the cone's axes are the pixel footprint's");

    const auto gradient = [&](const vec3 axis) {
      return shader::footprintGradient(axis, edge1, edge2, Triangle::uvChange(edge1), Triangle::uvChange(edge2));
    };
    const vec2 texture = axisLengths(vec3(gradient(across), 0.0f), vec3(gradient(along), 0.0f));
    const vec2 bruteTexture = axisLengths(vec3(Triangle::uvChange(pixelSteps.first), 0.0f),
                                          vec3(Triangle::uvChange(pixelSteps.second), 0.0f));

    check(nearly(texture.x, bruteTexture.x, 0.04f) && nearly(texture.y, bruteTexture.y, 0.04f),
          name + ": the gradients are the neighboring pixels' texture coordinate changes");

    for (const vec3 axis : { across, along })
    {
      const vec2 expected = Triangle::uvChange(axis);

      check(glm::length(gradient(axis) - expected) <= 1e-3f * glm::length(expected),
            name + ": a gradient is the texture coordinate's change along its axis");
    }
  }

  void testAgainstNeighborRays()
  {
    const Pinhole camera { .eye = { 0.0f, 2.0f, 0.0f }, .pitch = 0.12f, .tanHalfFov = 0.41f, .height = 1080.0f };
    const Triangle triangle;

    for (const vec2 pixel : { vec2(0.0f, 0.0f), vec2(120.0f, -60.0f), vec2(-150.0f, 40.0f) })
    {
      const auto hit = [&](const vec2 offset) {
        const vec3 direction = camera.toWorld(camera.viewDirection(pixel + offset));

        return camera.eye + direction * hitDistance(camera.eye, direction, triangle.plane());
      };

      const vec3 direction = camera.toWorld(camera.viewDirection(pixel));
      const float distance = hitDistance(camera.eye, direction, triangle.plane());

      compareFootprints(triangle, direction, shader::coneWidthAt(0.0f, camera.spread(pixel), distance),
                        { hit({ 0.5f, 0.0f }) - hit({ -0.5f, 0.0f }), hit({ 0.0f, 0.5f }) - hit({ 0.0f, -0.5f }) },
                        "floor pixel " + std::to_string(static_cast<int>(pixel.x)));
    }
  }

  void testMirror()
  {
    const Pinhole camera { .eye = { 0.0f, 2.0f, 0.0f }, .pitch = 0.05f, .tanHalfFov = 0.41f, .height = 1080.0f };
    const Plane mirror { .point = { 0.0f, 0.0f, -9.0f }, .normal = { 0.0f, 0.0f, 1.0f } };
    const Triangle floor { .p0 = { -20.0f, 0.0f, 0.0f }, .p1 = { 20.0f, 0.0f, 0.0f }, .p2 = { 0.0f, 0.0f, 40.0f } };
    const vec2 pixel(40.0f, -150.0f);

    // Where a pixel's ray meets the floor behind the camera after bouncing off the mirror, and the two legs' lengths
    const auto bounce = [&](const vec2 offset) {
      const vec3 direction = camera.toWorld(camera.viewDirection(pixel + offset));
      const float first = hitDistance(camera.eye, direction, mirror);
      const vec3 corner = camera.eye + direction * first;
      const vec3 reflected = glm::reflect(direction, mirror.normal);
      const float second = hitDistance(corner, reflected, floor.plane());

      return std::pair(corner + reflected * second, vec2(first, second));
    };

    const vec3 reflected = glm::reflect(camera.toWorld(camera.viewDirection(pixel)), mirror.normal);
    const vec2 legs = bounce({ 0.0f, 0.0f }).second;
    const float spread = camera.spread(pixel);
    const float width = shader::coneWidthAt(shader::coneWidthAt(0.0f, spread, legs.x), spread, legs.y);

    check(legs.x > 0.0f && legs.y > 0.0f, "the reflected ray reaches the floor");
    check(nearly(width, spread * (legs.x + legs.y)), "a mirror gives the width of the unfolded straight path");
    compareFootprints(floor, reflected, width,
                      { bounce({ 0.5f, 0.0f }).first - bounce({ -0.5f, 0.0f }).first,
                        bounce({ 0.0f, 0.5f }).first - bounce({ 0.0f, -0.5f }).first },
                      "reflected floor");
  }

  void testDegenerate()
  {
    const vec3 edge(1.0f, 2.0f, 3.0f);
    const vec2 uvEdge(1.0f, 0.0f);
    const vec3 axis(0.1f, 0.0f, 0.0f);

    check(shader::footprintGradient(axis, edge, edge * 2.0f, uvEdge, uvEdge) == vec2(0.0f), "parallel edges give 0");
    check(shader::footprintGradient(axis, vec3(0.0f), edge, uvEdge, uvEdge) == vec2(0.0f), "a zero edge gives 0");
  }

  std::vector<std::string> readLines(const std::filesystem::path& path)
  {
    std::ifstream file(path);
    std::vector<std::string> lines;

    for (std::string line; std::getline(file, line);)
    {
      lines.push_back(line);
    }

    return lines;
  }

  bool contains(const std::string& text,
                const std::string& part)
  {
    return text.find(part) != std::string::npos;
  }

  bool anyContains(const std::vector<std::string>& lines,
                   const std::string& part)
  {
    return std::ranges::any_of(lines, [&](const std::string& line) { return contains(line, part); });
  }

  // Color rays use payload location 0, the last argument of traceRayEXT; shadow rays do not carry the cone
  bool isColorTrace(const std::vector<std::string>& lines,
                    const size_t start)
  {
    for (size_t i = start + 1; i < lines.size(); i++)
    {
      if (contains(lines[i], ");"))
      {
        // Without the comment, and without the carriage return of a Windows checkout read elsewhere
        const std::string argument = lines[i - 1].substr(0, lines[i - 1].find("//"));
        const size_t first = argument.find_first_not_of(" \t\r");

        return first != std::string::npos
               && argument.substr(first, argument.find_last_not_of(" \t\r") - first + 1) == "0";
      }
    }

    return false;
  }

  // Whether the traced ray starts where the shader's own ray did, so it has the same cone
  bool restartsRay(const std::vector<std::string>& lines,
                   const size_t start)
  {
    for (size_t i = start; i < lines.size() && !contains(lines[i], ");"); i++)
    {
      if (contains(lines[i], " gl_WorldRayOriginEXT,"))
      {
        return true;
      }
    }

    return false;
  }

  // Each color ray a closest hit shader traces has its cone width set since the trace before it, or needs no other
  int checkTracedWidths(const std::vector<std::string>& lines,
                        const std::string& name)
  {
    int traces = 0;
    bool set = false;

    for (size_t i = 0; i < lines.size(); i++)
    {
      set = set || contains(lines[i], "payload.coneWidth =");

      if (contains(lines[i], "traceRayEXT(") && isColorTrace(lines, i))
      {
        check(set || restartsRay(lines, i), name + " line " + std::to_string(i + 1) + ": the traced ray's cone width is set");
        set = false;
        ++traces;
      }
    }

    return traces;
  }

  void checkShaders()
  {
    int hitShaders = 0;
    int traces = 0;

    for (const auto& entry : std::filesystem::directory_iterator(VKE_RAY_TRACING_SHADERS))
    {
      const auto path = entry.path();
      const std::string name = path.filename().string();
      const bool closestHit = path.extension() == ".rchit";

      // The include files that sample at a hit, and the shader that takes hits from a ray query
      const bool sharedHit = name == "FoliageHit.glsl" || name == "HitGeometry.glsl" || name == "VolumeHit.glsl" ||
                             name == "RayQueryShading.glsl";

      if (!closestHit && path.extension() != ".rahit" && !sharedHit)
      {
        continue;
      }

      const auto lines = readLines(path);
      ++hitShaders;

      check(!anyContains(lines, "texture("), name + " samples with gradients, not texture()");
      check(!anyContains(lines, "textureLod("), name + " samples with gradients, not a mip level");

      if (closestHit)
      {
        traces += checkTracedWidths(lines, name);
      }
    }

    check(hitShaders >= 9 && traces >= 4, "the scan found the hit shaders and their traces");

    const auto rayGeneration = readLines(std::filesystem::path(VKE_RAY_TRACING_SHADERS) / "object.rgen");
    check(anyContains(rayGeneration, "payload.coneWidth = 0.0;"), "camera rays start with no width");
    check(anyContains(rayGeneration, "payload.coneSpread = raySpread("), "camera rays spread by the pixel's size");
  }

} // namespace

int main()
{
  testWidth();
  testHeadOn();
  testGrazing();
  testAgainstNeighborRays();
  testMirror();
  testDegenerate();
  checkShaders();

  std::cout << g_checks - g_failures << '/' << g_checks << " ray cone checks passed\n";

  return g_failures == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
