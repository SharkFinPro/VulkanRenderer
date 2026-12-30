// Headless checks of the levels of detail made from a model's triangles (ModelLod.h). No engine, no GPU: ctest runs this.
#include "source/components/assets/objects/ModelLod.h"
#include "source/components/assets/objects/VertexSnap.h"
#include "source/utilities/JobPool.h"
#include <glm/geometric.hpp>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <map>
#include <numbers>
#include <string>
#include <utility>
#include <vector>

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

  struct Geometry {
    std::vector<vke::Vertex> vertices;
    std::vector<uint32_t> indices;
  };

  // Two triangles for each cell of a grid of columns by rows vertices
  std::vector<uint32_t> gridIndices(const uint32_t columns,
                                    const uint32_t rows)
  {
    std::vector<uint32_t> indices;

    for (uint32_t row = 0; row + 1 < rows; ++row)
    {
      for (uint32_t column = 0; column + 1 < columns; ++column)
      {
        const uint32_t top = row * columns + column;
        const uint32_t bottom = top + columns;

        indices.insert(indices.end(), { top, top + 1, bottom, top + 1, bottom + 1, bottom });
      }
    }

    return indices;
  }

  // Its seam's two sides are computed apart, so their positions differ by rounding, and the pole rows are degenerate
  Geometry createSphere(const uint32_t rings,
                        const float radius = 1.0f)
  {
    const uint32_t segments = rings * 2;
    Geometry sphere;

    for (uint32_t ring = 0; ring <= rings; ++ring)
    {
      const float v = static_cast<float>(ring) / static_cast<float>(rings);
      const float polar = v * std::numbers::pi_v<float>;

      for (uint32_t segment = 0; segment <= segments; ++segment)
      {
        const float u = static_cast<float>(segment) / static_cast<float>(segments);
        const float azimuth = u * 2.0f * std::numbers::pi_v<float>;
        const glm::vec3 point { std::sin(polar) * std::cos(azimuth), std::cos(polar),
                                std::sin(polar) * std::sin(azimuth) };

        sphere.vertices.push_back({ .pos = point * radius, .normal = point, .texCoord = { u, v } });
      }
    }

    sphere.indices = gridIndices(segments + 1, rings + 1);

    return sphere;
  }

  // An open sheet of gentle hills
  Geometry createSheet(const uint32_t size,
                       const glm::vec3 offset = glm::vec3(0.0f))
  {
    Geometry sheet;

    for (uint32_t row = 0; row < size; ++row)
    {
      for (uint32_t column = 0; column < size; ++column)
      {
        const float x = static_cast<float>(column) / static_cast<float>(size - 1);
        const float z = static_cast<float>(row) / static_cast<float>(size - 1);
        const float height = std::sin(x * 7.0f) * std::cos(z * 5.0f) * 0.05f;

        sheet.vertices.push_back({ .pos = glm::vec3(x, height, z) + offset, .normal = { 0.0f, 1.0f, 0.0f },
                                   .texCoord = { x, z } });
      }
    }

    sheet.indices = gridIndices(size, size);

    return sheet;
  }

  // As a file without shared vertices is imported
  Geometry unshare(const Geometry& geometry)
  {
    Geometry unshared;

    for (const uint32_t index : geometry.indices)
    {
      unshared.indices.push_back(static_cast<uint32_t>(unshared.vertices.size()));
      unshared.vertices.push_back(geometry.vertices[index]);
    }

    return unshared;
  }

  void append(Geometry& geometry,
              const Geometry& other)
  {
    const auto first = static_cast<uint32_t>(geometry.vertices.size());
    geometry.vertices.insert(geometry.vertices.end(), other.vertices.begin(), other.vertices.end());

    for (const uint32_t index : other.indices)
    {
      geometry.indices.push_back(first + index);
    }
  }

  vke::ModelLods generate(const Geometry& geometry)
  {
    return vke::generateModelLods(geometry.vertices, geometry.indices, {});
  }

  // Rounding, which differs between compilers, and the simplifier's version may decide whether a last level is worth it
  bool haveAboutAsManyLevels(const vke::ModelLods& a,
                             const vke::ModelLods& b)
  {
    const size_t most = std::max(a.levels.size(), b.levels.size());

    return !a.levels.empty() && !b.levels.empty() && most - std::min(a.levels.size(), b.levels.size()) <= 1;
  }

  std::span<const uint32_t> levelIndices(const vke::ModelLods& lods,
                                         const vke::ModelLod& level)
  {
    return std::span(lods.indices).subspan(level.firstIndex, level.indexCount);
  }

  // What holds for the levels of any mesh
  void checkChain(const Geometry& geometry,
                  const vke::ModelLods& lods,
                  const std::string& name)
  {
    size_t previousCount = geometry.indices.size();
    size_t end = 0;
    float previousError = 0.0f;
    bool ranges = true;
    bool smaller = true;
    bool errors = true;

    for (const vke::ModelLod& level : lods.levels)
    {
      ranges = ranges && level.firstIndex == end && level.indexCount > 0 && level.indexCount % 3 == 0;
      smaller = smaller && level.indexCount <= previousCount * 3 / 4;
      errors = errors && std::isfinite(level.error) && level.error >= previousError;

      end = static_cast<size_t>(level.firstIndex) + level.indexCount;
      previousCount = level.indexCount;
      previousError = level.error;
    }

    check(ranges && end == lods.indices.size(), name + ": the levels' ranges follow each other and fill the indices");
    check(smaller, name + ": every level has at least a quarter fewer triangles than the one before");
    check(errors, name + ": the errors are finite and never decrease");
    check(lods.levels.size() <= vke::s_maxModelLods, name + ": no more levels than a draw can name");
    check(std::ranges::all_of(lods.indices, [&](const uint32_t index) { return index < geometry.vertices.size(); }),
          name + ": every index is a vertex of the mesh");
  }

  // Whether every edge has a triangle on both sides, taking the vertices at one point as one
  bool isClosed(const std::vector<glm::vec3>& positions,
                const std::span<const uint32_t> indices)
  {
    using Point = std::array<float, 3>;
    std::map<std::pair<Point, Point>, int> edges;

    for (size_t i = 0; i < indices.size(); i += 3)
    {
      for (size_t corner = 0; corner < 3; ++corner)
      {
        const glm::vec3 a = positions[indices[i + corner]];
        const glm::vec3 b = positions[indices[i + (corner + 1) % 3]];
        const Point from { a.x, a.y, a.z };
        const Point to { b.x, b.y, b.z };

        // An edge and its reverse cancel out; one without length has no sides
        if (from != to)
        {
          edges[{ std::min(from, to), std::max(from, to) }] += from < to ? 1 : -1;
        }
      }
    }

    return std::ranges::all_of(edges, [](const auto& edge) { return edge.second == 0; });
  }

  void checkSphere()
  {
    const Geometry sphere = createSphere(100);
    const vke::ModelLods lods = generate(sphere);

    checkChain(sphere, lods, "sphere");
    check(lods.levels.size() >= 3, "a sphere of 40,000 triangles gets several levels");

    const std::vector<glm::vec3> positions = vke::snapPositions(sphere.vertices, 2.0e-6f);
    check(isClosed(positions, sphere.indices), "the sphere itself is closed");

    bool closed = true;
    bool within = true;

    for (const vke::ModelLod& level : lods.levels)
    {
      const std::span<const uint32_t> indices = levelIndices(lods, level);
      closed = closed && isClosed(positions, indices);

      for (size_t i = 0; i < indices.size(); i += 3)
      {
        const glm::vec3 center = (positions[indices[i]] + positions[indices[i + 1]] + positions[indices[i + 2]]) / 3.0f;

        // The error is the simplifier's estimate, and the sphere's own triangles are up to 0.0005 inside of it
        within = within && 1.0f - glm::length(center) <= level.error * 1.5f + 0.002f;
      }
    }

    check(closed, "no level of the sphere opens");
    check(within, "no level strays much further than its error");
  }

  // Uneven, so that the triangles on either side of the seam differ and would not be simplified alike by themselves
  void checkSeam()
  {
    Geometry sphere = createSphere(100);

    for (vke::Vertex& vertex : sphere.vertices)
    {
      vertex.pos *= 1.0f + 0.1f * std::sin(vertex.pos.x * 9.0f + vertex.pos.y * 4.0f) * std::cos(vertex.pos.z * 7.0f);
    }

    const std::vector<glm::vec3> positions = vke::snapPositions(sphere.vertices, 2.0e-6f);
    const vke::ModelLods lods = generate(sphere);

    // The first and last vertex of the middle ring
    check(sphere.vertices[50 * 201].pos != sphere.vertices[50 * 201 + 200].pos, "the seam's sides differ by rounding");
    check(isClosed(positions, sphere.indices) && lods.levels.size() >= 3, "the uneven sphere is closed and has levels");
    check(std::ranges::all_of(lods.levels, [&](const vke::ModelLod& level) {
      return isClosed(positions, levelIndices(lods, level));
    }), "no level opens at a texture seam whose sides differ by rounding");
  }

  void checkScale()
  {
    const vke::ModelLods unit = generate(createSphere(40));
    const vke::ModelLods large = generate(createSphere(40, 1000.0f));

    check(haveAboutAsManyLevels(unit, large), "a mesh a thousand times as large gets about as many levels");

    bool scaled = true;

    for (size_t i = 0; i < std::min(unit.levels.size(), large.levels.size()); ++i)
    {
      // Rounding decides between equally good steps, so only about
      const float ratio = large.levels[i].error / unit.levels[i].error;
      scaled = scaled && ratio > 500.0f && ratio < 2000.0f;
    }

    check(scaled, "the errors are in the model's units");
  }

  void checkOpenMesh()
  {
    const Geometry sheet = createSheet(80);
    const vke::ModelLods lods = generate(sheet);

    checkChain(sheet, lods, "sheet");
    check(!lods.levels.empty(), "an open mesh gets levels");

    bool covers = true;

    for (const vke::ModelLod& level : lods.levels)
    {
      glm::vec3 low(2.0f);
      glm::vec3 high(-2.0f);

      for (const uint32_t index : levelIndices(lods, level))
      {
        low = glm::min(low, sheet.vertices[index].pos);
        high = glm::max(high, sheet.vertices[index].pos);
      }

      const float margin = level.error * 1.5f + 0.002f;
      covers = covers && low.x <= margin && low.z <= margin && high.x >= 1.0f - margin && high.z >= 1.0f - margin;
    }

    check(covers, "an open mesh keeps its border within about the error");
  }

  // Along an axis it has no extent in, where its own size is far below the rounding
  void checkFarMesh()
  {
    Geometry sheet;

    for (uint32_t i = 0; i < 1600; ++i)
    {
      sheet.vertices.push_back({ .pos = { static_cast<float>(i % 40), 1.0e20f, static_cast<float>(i / 40) },
                                 .normal = { 0.0f, 1.0f, 0.0f } });
    }

    sheet.indices = gridIndices(40, 40);

    checkChain(sheet, generate(sheet), "a mesh far from its origin");
  }

  void checkUnsharedVertices()
  {
    const Geometry shared = createSheet(40);
    const Geometry unshared = unshare(shared);
    const vke::ModelLods lods = generate(unshared);

    checkChain(unshared, lods, "unshared vertices");
    check(haveAboutAsManyLevels(lods, generate(shared)),
          "a mesh whose triangles share no vertices gets about the levels of one whose triangles do");
  }

  void checkIslands()
  {
    Geometry islands;

    for (int i = 0; i < 20; ++i)
    {
      append(islands, createSheet(12, { static_cast<float>(i) * 3.0f, 0.0f, 0.0f }));
    }

    const vke::ModelLods lods = generate(islands);

    checkChain(islands, lods, "islands");
    check(!lods.levels.empty(), "a mesh of separate parts gets levels");
  }

  void checkDegenerateTriangles()
  {
    Geometry mesh = createSheet(40);

    for (uint32_t i = 0; i < 600; ++i)
    {
      mesh.indices.insert(mesh.indices.end(), { i, i, i + 1 });
    }

    const vke::ModelLods lods = generate(mesh);

    checkChain(mesh, lods, "zero-area triangles");
    check(!lods.levels.empty(), "zero-area triangles do not keep a mesh from getting levels");

    Geometry point = createSheet(40);

    for (vke::Vertex& vertex : point.vertices)
    {
      vertex.pos = glm::vec3(3.0f);
    }

    check(generate(point).levels.empty(), "a mesh whose vertices are all at one point gets no levels");
  }

  // Triangles that touch nothing and point every way: leaving one out would open a hole as large as it
  void checkSoup()
  {
    Geometry soup;
    uint32_t state = 1;
    const auto random = [&state] {
      state = state * 1664525u + 1013904223u;
      return static_cast<float>(state >> 8) / 16777216.0f;
    };

    for (uint32_t i = 0; i < 3000; ++i)
    {
      const glm::vec3 pos(random(), random(), random());
      soup.vertices.push_back({ .pos = pos, .normal = { 0.0f, 1.0f, 0.0f }, .texCoord = { random(), random() } });
      soup.indices.push_back(i);
    }

    const vke::ModelLods lods = generate(soup);

    checkChain(soup, lods, "triangle soup");
    check(lods.levels.empty(), "a mesh that does not simplify gets no levels");
  }

  void checkWithoutLevels()
  {
    check(generate({}).levels.empty(), "an empty mesh gets no levels");
    check(generate(createSphere(7)).levels.empty(), "a mesh below the smallest size gets no levels");

    vke::CancellationToken cancelled;
    cancelled.cancel();
    const Geometry sphere = createSphere(20);

    check(!generate(sphere).levels.empty(), "a mesh above it gets some");
    check(vke::generateModelLods(sphere.vertices, sphere.indices, cancelled).levels.empty(),
          "a cancelled generation stops");
  }

  void checkNonFinite()
  {
    const float nan = std::numeric_limits<float>::quiet_NaN();

    Geometry position = createSphere(20);
    position.vertices[50].pos.y = nan;
    check(generate(position).levels.empty(), "a position that is not a number gives no levels");

    Geometry attributes = createSphere(20);

    for (size_t i = 0; i < attributes.vertices.size(); i += 3)
    {
      attributes.vertices[i].normal.x = nan;
      attributes.vertices[i].texCoord.y = std::numeric_limits<float>::infinity();
    }

    const vke::ModelLods lods = generate(attributes);

    checkChain(attributes, lods, "attributes that are not finite");
    check(!lods.levels.empty(), "a normal or texture coordinate that is not finite is ignored");
  }

  void checkSnap()
  {
    const std::vector<vke::Vertex> vertices {
      { .pos = { 0.5f, -0.0f, 0.25f } },
      { .pos = { 0.5000005f, 0.0f, 0.25f } },
      { .pos = { 0.50001f, 0.0f, 0.25f } },
      { .pos = { 0.5f, -0.0000005f, 0.2499995f } }
    };
    const std::vector<glm::vec3> snapped = vke::snapPositions(vertices, 1.0e-6f);

    check(snapped.size() == 4 && snapped[1] == snapped[0] && snapped[3] == snapped[0],
          "positions within the distance become the first one");
    check(snapped.size() == 4 && snapped[2] == vertices[2].pos, "a position further off stays");

    // Pairs across every kind of cell border
    std::vector<vke::Vertex> pairs;

    for (int i = 0; i < 2000; ++i)
    {
      const glm::vec3 pos = glm::vec3(0.123f, -0.077f, 0.031f) + static_cast<float>(i) * 2.3e-6f;
      pairs.push_back({ .pos = pos });
      pairs.push_back({ .pos = pos + glm::vec3(4.0e-7f, -4.0e-7f, 4.0e-7f) });
    }

    const std::vector<glm::vec3> met = vke::snapPositions(pairs, 1.0e-6f);
    bool together = true;

    for (size_t i = 0; i < met.size(); i += 2)
    {
      together = together && met[i] == met[i + 1] && met[i] == pairs[i].pos;
    }

    check(together, "close positions meet wherever they are");
    check(vke::snapPositions({}, 1.0f).empty(), "no positions snap to none");
  }

} // namespace

int main()
{
  checkSphere();
  checkSeam();
  checkScale();
  checkOpenMesh();
  checkFarMesh();
  checkUnsharedVertices();
  checkIslands();
  checkDegenerateTriangles();
  checkSoup();
  checkWithoutLevels();
  checkNonFinite();
  checkSnap();

  if (g_failures > 0)
  {
    std::cout << g_failures << " of " << g_checks << " checks failed\n";
    return EXIT_FAILURE;
  }

  std::cout << g_checks << " checks passed\n";
  return EXIT_SUCCESS;
}
