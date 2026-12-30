#include "Check.h"
#include "utilities/TextureDemand.h"
#include "utilities/UvDensity.h"
#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <optional>
#include <random>
#include <span>
#include <string>
#include <vector>

namespace {

  struct Vertex {
    glm::vec3 pos;
    glm::vec2 texCoord;
  };

  constexpr float viewHeight = 1000.0f;
  constexpr float aspect = 1.6f;

  float densityOf(const std::span<const Vertex> vertices)
  {
    std::vector<uint32_t> indices(vertices.size());

    for (uint32_t i = 0; i < indices.size(); ++i)
    {
      indices[i] = i;
    }

    return vke::leastUvDensitySquared<Vertex>(vertices, indices);
  }

  bool isNear(const float value,
              const float expected)
  {
    return std::abs(value - expected) <= 0.001f * expected;
  }

  void checkDensity()
  {
    // Twice as many texels along x as along y
    const std::array triangle { Vertex { { 0, 0, 0 }, { 0, 0 } }, Vertex { { 2, 0, 0 }, { 1, 0 } },
                                Vertex { { 0, 4, 0 }, { 0, 1 } } };

    const float exact = vke::uvDensitySquared({ 2, 0, 0 }, { 0, 4, 0 }, { 1, 0 }, { 0, 1 }, 64.0f);
    check(isNear(exact, 1.0f / 16.0f), "the density is that of the direction the texture is stretched along");

    const float density = densityOf(triangle);
    check(density <= 1.0f / 16.0f && density > 1.0f / 20.1f,
          "a mesh's is rounded down, by less than a sixth of a level");

    bool close = true;

    for (float size = 0.01f; size < 100.0f; size *= 1.03f)
    {
      const float whole = densityOf(std::array { Vertex { { 0, 0, 0 }, { 0, 0 } }, Vertex { { size, 0, 0 }, { 1, 0 } },
                                                 Vertex { { 0, size, 0 }, { 0, 1 } } }) * size * size;
      close = close && whole <= 1.0001f && whole > 0.7999f;
    }

    check(close, "at any scale");

    check(densityOf(std::array { triangle[0], triangle[1], Vertex { { 0, 4, 0 }, { 0.5f, 0 } } }) == 0.0f,
          "a line of the texture stretched over a triangle has none");
    check(densityOf(std::array { triangle[0], triangle[1], triangle[1] }) == 0.0f, "nor has a mesh without area");
    check(densityOf({}) == 0.0f, "nor an empty one");

    const float inf = std::numeric_limits<float>::infinity();
    check(densityOf(std::array { triangle[0], triangle[1], Vertex { { 0, 4, 0 }, { inf, 1 } } }) == 0.0f,
          "nor one with coordinates that are no numbers");
  }

  void checkOutliers()
  {
    std::vector<Vertex> vertices;

    for (int i = 0; i < 2000; ++i)
    {
      vertices.push_back({ { 0, 0, 0 }, { 0, 0 } });
      vertices.push_back({ { 1, 0, 0 }, { 1, 0 } });
      vertices.push_back({ { 0, 1, 0 }, { 0, 1 } });
    }

    vertices[2].texCoord = { 0, 0 };
    check(densityOf(vertices) == 1.0f, "one bad triangle in two thousand does not count");

    for (size_t i = 0; i < 30; i += 3)
    {
      vertices[i + 2].texCoord = { 0, 0.125f };
    }

    check(densityOf(vertices) < 0.02f, "ten do");
  }

  void checkLevels()
  {
    vke::TextureDemand demand;
    check(demand.isNone() && vke::demandedMipLevels(demand, 1024, 1024, 11) == 0, "what nothing draws needs nothing");

    const auto levelsAt = [](const float texelsPerPixel, const uint32_t width = 1024, const uint32_t height = 1024) {
      const float coords = texelsPerPixel / static_cast<float>(std::min(width, height));
      vke::TextureDemand noted;
      noted.note(coords * coords, true);
      return vke::demandedMipLevels(noted, width, height, 11);
    };

    check(levelsAt(0.5f) == 11 && levelsAt(1.0f) == 11 && levelsAt(1.9f) == 11,
          "below two texels a pixel all levels show");
    check(levelsAt(2.1f) == 10 && levelsAt(4.1f) == 9, "each doubling makes one more needless");
    check(levelsAt(1.0e9f) == 1, "down to the last");
    check(levelsAt(2.1f, 1024, 256) == 10, "a side that is shorter has fewer texels to show");

    demand.note(0.25f, false);
    demand.note(0.0625f, false);
    demand.note(1.0f, true);
    check(demand.coordsPerPixelSquared == 0.0625f && demand.seen, "the finest use counts, and whether any is seen");

    demand.note(std::numeric_limits<float>::quiet_NaN(), false);
    check(demand.coordsPerPixelSquared == 0.0f, "what is no number needs all");
  }

  // The texture coordinates a pixel sees of a plane: where its ray meets it
  struct Plane {
    glm::vec3 origin;
    glm::vec3 edge1;
    glm::vec3 edge2;
    glm::vec2 uv1;
    glm::vec2 uv2;

    [[nodiscard]] std::optional<glm::vec2> coordinates(const glm::vec3 direction) const
    {
      // direction * t = origin + edge1 * a + edge2 * b
      const glm::vec3 solution = glm::inverse(glm::mat3(direction, -edge1, -edge2)) * origin;

      return solution.x > 0.0f ? std::optional(uv1 * solution.y + uv2 * solution.z) : std::nullopt;
    }
  };

  // The finest level an anisotropic sampler reads for a pixel: the shorter axis of its footprint sets it
  float finestSampled(const glm::vec2 dx,
                      const glm::vec2 dy,
                      const float textureSize)
  {
    const float sum = glm::dot(dx, dx) + glm::dot(dy, dy);
    const float product = dx.x * dy.y - dx.y * dy.x;
    const float larger = (sum + std::sqrt(std::max(sum * sum - 4.0f * product * product, 0.0f))) * 0.5f;

    return 0.5f * std::log2(product * product / larger * textureSize * textureSize);
  }

  // How many levels coarser than the finest demanded one a sampler reads where direction meets the plane. Nothing where
  // the pixels straddle the horizon, or floats run out.
  std::optional<float> levelsToSpare(const vke::LodCamera& camera,
                                     const Plane& plane,
                                     const glm::vec3 direction,
                                     const float pixelSize)
  {
    constexpr uint32_t textureSize = 4096;
    constexpr uint32_t levels = 13;

    const glm::vec3 cross = glm::cross(plane.edge1, plane.edge2);
    const float density = vke::uvDensitySquared(plane.edge1, plane.edge2, plane.uv1, plane.uv2, glm::dot(cross, cross));

    const auto here = plane.coordinates(direction);
    const auto right = plane.coordinates(direction + glm::vec3(pixelSize, 0, 0));
    const auto below = plane.coordinates(direction + glm::vec3(0, pixelSize, 0));

    if (!here || !right || !below || density < 1.0e-6f ||
        std::abs(glm::dot(glm::normalize(cross), direction)) < 0.05f)
    {
      return std::nullopt;
    }

    const float allowed = vke::allowedLodErrorSquared(camera, vke::AABB { plane.origin, plane.origin });

    vke::TextureDemand demand;
    demand.note(vke::coordsPerPixelSquared(allowed, density, 1.0f, glm::vec2(1.0f)), true);

    const auto finest = static_cast<float>(levels - vke::demandedMipLevels(demand, textureSize, textureSize, levels));

    return std::max(finestSampled(*right - *here, *below - *here, textureSize), 0.0f) - finest;
  }

  // Random planes seen through random pixels: no sampler may want a level the demand leaves out
  void checkAgainstSampler()
  {
    glm::mat4 projection = glm::perspective(glm::radians(70.0f), aspect, 0.1f, 1000.0f);
    projection[1][1] *= -1.0f;

    const vke::LodCamera camera = vke::makeTextureCamera(glm::vec3(0.0f), projection, viewHeight);
    const float tangent = std::tan(glm::radians(35.0f));

    std::mt19937 random(7);
    std::uniform_real_distribution<float> unit(-1.0f, 1.0f);
    const auto vector = [&] { return glm::vec3(unit(random), unit(random), unit(random)); };

    int tested = 0;
    int tooCoarse = 0;
    float closest = 100.0f;

    for (int i = 0; i < 200000; ++i)
    {
      const glm::vec2 pixel(unit(random), unit(random));
      const glm::vec3 direction(pixel.x * tangent * aspect, pixel.y * tangent, -1.0f);
      const Plane plane { direction * (5.0f + 40.0f * std::abs(unit(random))), vector(), vector(),
                          { unit(random), unit(random) }, { unit(random), unit(random) } };

      if (const auto spare = levelsToSpare(camera, plane, direction, 2.0f / viewHeight * tangent))
      {
        ++tested;
        tooCoarse += *spare < -0.02f ? 1 : 0;
        closest = std::min(closest, *spare);
      }
    }

    check(tested > 100000, "most planes are tested");
    check(tooCoarse == 0, "no sampler wants a finer level than the demand (" + std::to_string(tooCoarse) + " do)");
    check(closest < 0.1f, "and some want just that");
  }

  void checkObject()
  {
    const float density = 4.0f;
    const float pixel = 0.01f;

    const float plain = vke::coordsPerPixelSquared(pixel, density, 1.0f, glm::vec2(1.0f));

    check(isNear(vke::coordsPerPixelSquared(pixel, density, 4.0f, glm::vec2(1.0f)), plain / 4.0f),
          "an object twice as large shows its texture twice as finely");
    check(isNear(vke::coordsPerPixelSquared(pixel, density, 1.0f, glm::vec2(8.0f, -2.0f)), plain * 4.0f),
          "one that repeats it shows less of each, by the axis that repeats it least");

    vke::TextureDemand demand;
    demand.note(vke::coordsPerPixelSquared(pixel, density, 0.0f, glm::vec2(1.0f)), true);
    check(demand.coordsPerPixelSquared == 0.0f, "one without a size needs all levels");

    glm::mat4 ortho = glm::ortho(-10.0f, 10.0f, -10.0f, 10.0f, 0.1f, 100.0f);
    const vke::LodCamera camera = vke::makeTextureCamera(glm::vec3(0.0f), ortho, viewHeight);
    check(isNear(vke::allowedLodErrorSquared(camera, { glm::vec3(50.0f), glm::vec3(60.0f) }), 0.0004f),
          "an orthographic view shows the same at any distance, in the corners too");
  }

} // namespace

void checkDemand()
{
  checkDensity();
  checkOutliers();
  checkLevels();
  checkAgainstSampler();
  checkObject();
}
