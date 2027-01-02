// The checks of how often a mesh is smoothed: a bump on sheets of different fineness, smoothed as often as asked for,
// spreads as far on each, and of what smoothing knows of a mesh
#include "RigChecks.h"
#include "source/components/assets/objects/RigSmoothing.h"
#include <glm/geometric.hpp>
#include <glm/vec3.hpp>
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

  using namespace rigTest;

  struct Sheet {
    std::vector<vke::Vertex> vertices;
    std::vector<uint32_t> indices;
  };

  // A square of cells by cells squares, each cut into two triangles
  Sheet makeSheet(const uint32_t cells,
                  const float spacing)
  {
    Sheet sheet;
    const uint32_t side = cells + 1;

    for (uint32_t i = 0; i < side * side; ++i)
    {
      sheet.vertices.push_back({ .pos = { spacing * static_cast<float>(i % side),
                                          spacing * static_cast<float>(i / side), 0.0f } });
    }

    for (uint32_t y = 0; y < cells; ++y)
    {
      for (uint32_t x = 0; x < cells; ++x)
      {
        const uint32_t i = y * side + x;
        sheet.indices.insert(sheet.indices.end(), { i, i + 1, i + side + 1, i, i + side + 1, i + side });
      }
    }

    return sheet;
  }

  // The same triangles, none of which shares a vertex
  Sheet splitSheet(const Sheet& sheet)
  {
    Sheet split;

    for (const uint32_t index : sheet.indices)
    {
      split.indices.push_back(static_cast<uint32_t>(split.vertices.size()));
      split.vertices.push_back(sheet.vertices[index]);
    }

    return split;
  }

  vke::SmoothingMesh makeMesh(const Sheet& sheet)
  {
    return vke::makeSmoothingMesh(sheet.vertices, std::vector<vke::SkinVertex>(sheet.vertices.size()), sheet.indices);
  }

  float measureStep(const Sheet& sheet)
  {
    return vke::measureSmoothingStep(makeMesh(sheet), sheet.vertices);
  }

  // How far from the middle a bump there is after the passes, as a root mean square
  double spreadBump(const Sheet& sheet,
                    const uint32_t passes)
  {
    const vke::SmoothingMesh mesh = makeMesh(sheet);
    const size_t middle = sheet.vertices.size() / 2;
    std::vector<glm::vec3> heights(sheet.vertices.size(), glm::vec3(0.0f));
    heights[middle].z = 1.0f;
    heights = vke::smoothPoints(mesh, heights, passes);

    double sum = 0.0;
    double total = 0.0;

    for (size_t i = 0; i < heights.size(); ++i)
    {
      const double distance = glm::length(sheet.vertices[i].pos - sheet.vertices[middle].pos);
      sum += heights[i].z * distance * distance;
      total += heights[i].z;
    }

    return std::sqrt(sum / total);
  }

  void checkReach()
  {
    constexpr float reach = vke::s_smoothingReach;
    uint32_t fewest = std::numeric_limits<uint32_t>::max();
    uint32_t most = 0;

    for (const float spacing : { 0.005f, 0.01f, 0.02f })
    {
      // Wide enough that next to nothing of the bump gets to an edge. An even count, for a vertex in the middle.
      const Sheet sheet = makeSheet(2 * static_cast<uint32_t>(std::lround(4.0f * reach / spacing)), spacing);
      const float step = measureStep(sheet);
      const uint32_t passes = vke::countSmoothingPasses(step, reach);
      const double spread = spreadBump(sheet, passes);
      const std::string name = "smoothing at " + std::to_string(spacing);

      check(passes > 0 && passes % 2 == 0, name + ": an even count");
      // An even count is at most one pass off, and each pass adds the square of the step
      check(std::abs(spread * spread - double { reach } * reach) <= 1.1 * step * step,
            name + ": spreads to the reach");

      fewest = std::min(fewest, passes);
      most = std::max(most, passes);
    }

    check(most > 10 * fewest, "smoothing: a finer sheet takes more passes");

    // The control: one count for all would not do
    const double coarse = spreadBump(makeSheet(40, 0.02f), 28);
    const double fine = spreadBump(makeSheet(80, 0.005f), 28);
    check(coarse > 3.5 * fine, "smoothing: the same count spreads further on a coarser sheet");
  }

  void checkStep()
  {
    const Sheet sheet = makeSheet(4, 3.0f);
    const float step = measureStep(sheet);
    const auto isStep = [step](const Sheet& other) {
      return std::abs(measureStep(other) - step) < 1e-4f;
    };

    // Of 16 squares: 40 sides of 9 squared, 16 diagonals of 18
    check(std::abs(step - std::sqrt((40.0f * 9.0f + 16.0f * 18.0f) / 56.0f)) < 1e-4f,
          "smoothing step: the root mean square of the edges");
    check(isStep(splitSheet(sheet)), "smoothing step: splitting vertices does not change it");
    check(measureStep({ .vertices = sheet.vertices, .indices = {} }) == 0.0f, "smoothing step: 0 without triangles");
  }

  void checkOddTriangles()
  {
    const Sheet sheet = makeSheet(4, 3.0f);
    const auto added = static_cast<uint32_t>(sheet.vertices.size());
    Sheet odd = sheet;
    odd.vertices.push_back({ .pos = glm::vec3(std::numeric_limits<float>::quiet_NaN()) });
    odd.vertices.push_back({ .pos = glm::vec3(std::numeric_limits<float>::infinity(), 0.0f, 0.0f) });
    odd.indices.insert(odd.indices.end(), { 0, 0, 1, 0, 1, 1, 1, 0, 1, added, 0, 1, 0, added, 1,
                                             0, 1, added, 0, 1, added + 1 });

    const vke::SmoothingMesh plain = makeMesh(sheet);
    const vke::SmoothingMesh mesh = makeMesh(odd);
    check(mesh.vertices.size() == plain.vertices.size() + 2 && mesh.neighbors == plain.neighbors &&
          mesh.corners.size() == plain.corners.size(), "smoothing mesh: triangles without area or place are left out");

    const std::vector<vke::SmoothingRest> rest = vke::measureSmoothingRest(mesh, odd.vertices, 4);
    check(std::ranges::all_of(rest, [](const vke::SmoothingRest& point) {
      return std::isfinite(glm::length(point.offset)) && std::isfinite(glm::length(point.normal));
    }), "smoothing rest: finite beside points that are not");
    check(rest[added].offset == glm::vec3(0.0f) && rest[added].normal == glm::vec3(0.0f),
          "smoothing rest: nothing for a point without neighbors");

    const std::vector<uint32_t> partial { 0, 1 };
    const std::vector<uint32_t> outside { 0, 1, added };
    check(throwsError<std::invalid_argument>([&] { (void)makeMesh({ sheet.vertices, partial }); }, "whole triangles"),
          "smoothing mesh: refuses part of a triangle");
    check(throwsError<std::invalid_argument>([&] { (void)makeMesh({ sheet.vertices, outside }); }, "no vertex"),
          "smoothing mesh: refuses an index past the vertices");
    check(throwsError<std::invalid_argument>([&] {
      (void)vke::makeSmoothingMesh(sheet.vertices, {}, sheet.indices);
    }, "SkinVertex"), "smoothing mesh: refuses vertices without joints");
    check(throwsError<std::invalid_argument>([&] { (void)vke::measureSmoothingStep(mesh, sheet.vertices); },
                                             "not the mesh's"), "smoothing step: refuses other vertices");
    check(throwsError<std::invalid_argument>([&] { (void)vke::measureSmoothingRest(mesh, sheet.vertices, 2); },
                                             "not the mesh's"), "smoothing rest: refuses other vertices");
    check(throwsError<std::invalid_argument>([&] { (void)vke::smoothPoints(mesh, {}, 2); }, "each point"),
          "smoothing: refuses another number of positions");
  }

  void checkMesh()
  {
    // Two triangles, the second of which has copies of the first one's vertices, one at -0 instead of 0
    const Sheet pair {
      .vertices = { { .pos = { 0.0f, 0.0f, 0.0f } }, { .pos = { 1.0f, 0.0f, 0.0f } }, { .pos = { 1.0f, 1.0f, 0.0f } },
                    { .pos = { -0.0f, 0.0f, 0.0f } }, { .pos = { 1.0f, 1.0f, 0.0f } }, { .pos = { 0.0f, 1.0f, 0.0f } } },
      .indices = { 0, 1, 2, 3, 4, 5 }
    };
    const vke::SmoothingMesh mesh = makeMesh(pair);

    check(mesh.points == std::vector<uint32_t> { 0, 1, 2, 0, 2, 3 }, "smoothing mesh: a point for each position");
    check(mesh.vertices == std::vector<uint32_t> { 0, 1, 2, 5 }, "smoothing mesh: the first vertex of each");
    check(mesh.firstNeighbors == std::vector<uint32_t> { 0, 3, 5, 8, 10 } &&
          mesh.neighbors == std::vector<uint32_t> { 1, 2, 3, 0, 2, 0, 1, 3, 0, 2 },
          "smoothing mesh: each neighbor once, across the seam too");
    check(mesh.firstCorners == std::vector<uint32_t> { 0, 2, 3, 5, 6 }, "smoothing mesh: the triangles around a point");
    check(mesh.corners[0].next == 1 && mesh.corners[0].last == 2 && mesh.corners[5].next == 0 &&
          mesh.corners[5].last == 2, "smoothing mesh: corners in the triangle's order");
  }

  // Lips: two triangles that touch along an edge, whose vertices there follow other joints
  void checkTouching()
  {
    const Sheet lips {
      .vertices = { { .pos = { 0.0f, 0.0f, 0.0f } }, { .pos = { 1.0f, 0.0f, 0.0f } }, { .pos = { 0.0f, 1.0f, 0.0f } },
                    { .pos = { 1.0f, 0.0f, 0.0f } }, { .pos = { 0.0f, 0.0f, 0.0f } }, { .pos = { 0.0f, -1.0f, 0.0f } } },
      .indices = { 0, 1, 2, 3, 4, 5 }
    };
    const vke::SkinVertex upper { .joints = { 1, 0, 0, 0 }, .weights = { 65535, 0, 0, 0 } };
    const vke::SkinVertex lower { .joints = { 2, 0, 0, 0 }, .weights = { 65535, 0, 0, 0 } };
    const std::vector<vke::SkinVertex> apart { upper, upper, upper, lower, lower, lower };
    const std::vector<vke::SkinVertex> together(6, upper);

    check(vke::makeSmoothingMesh(lips.vertices, apart, lips.indices).vertices.size() == 6,
          "smoothing mesh: vertices of other joints stay apart");
    check(vke::makeSmoothingMesh(lips.vertices, together, lips.indices).vertices.size() == 4,
          "smoothing mesh: those of the same joints do not");
  }

  void checkNormals()
  {
    // Around point 0, a triangle of twice the area of the other, which stands upright on it
    Sheet corner {
      .vertices = { { .pos = { 0.1f, 0.1f, 0.1f } }, { .pos = { 2.1f, 0.1f, 0.1f } }, { .pos = { 0.1f, 1.1f, 0.1f } },
                    { .pos = { 0.1f, 0.1f, 1.1f } } },
      .indices = { 0, 1, 2, 0, 2, 3 }
    };
    const auto normalOf = [](const Sheet& sheet) {
      return vke::measureSmoothingRest(makeMesh(sheet), sheet.vertices, 2).front().normal;
    };

    check(isNear(normalOf(corner), glm::normalize(glm::vec3(1.0f, 0.0f, 2.0f))),
          "smoothing rest: larger triangles weigh more in the normal");

    corner.indices.insert(corner.indices.end(), { 0, 2, 1, 0, 3, 2 });
    check(normalOf(corner) == glm::vec3(0.0f), "smoothing rest: no normal where both sides have triangles");
  }

  // A sheet with a ridge, so that smoothing takes something from it
  Sheet makeRidge()
  {
    Sheet sheet = makeSheet(12, 1.0f);

    for (vke::Vertex& vertex : sheet.vertices)
    {
      vertex.pos.z = 3.0f - std::abs(vertex.pos.x - 6.0f);
    }

    return sheet;
  }

  void checkRest()
  {
    constexpr uint32_t passes = 6;
    const Sheet sheet = makeRidge();
    const Sheet split = splitSheet(sheet);
    const vke::SmoothingMesh mesh = makeMesh(split);
    const std::vector<vke::SmoothingRest> rest = vke::measureSmoothingRest(mesh, split.vertices, passes);

    std::vector<glm::vec3> positions;

    for (const uint32_t vertex : mesh.vertices)
    {
      positions.push_back(split.vertices[vertex].pos);
    }

    const std::vector<glm::vec3> smoothed = vke::smoothPoints(mesh, positions, passes);

    bool restored = true;
    float most = 0.0f;

    for (size_t i = 0; i < rest.size(); ++i)
    {
      restored = restored && isNear(smoothed[i] + rest[i].offset, positions[i]);
      most = std::max(most, glm::length(rest[i].offset));
    }

    check(rest.size() == sheet.vertices.size(), "smoothing rest: one for each point of a split sheet");
    check(restored && most > 0.5f, "smoothing rest: puts back what the passes take");

    // In the middle of the slope up to the ridge
    const size_t slope = mesh.points[static_cast<size_t>(std::ranges::find(split.vertices, glm::vec3(3.0f, 6.0f, 0.0f),
                                                                           &vke::Vertex::pos) -
                                                         split.vertices.begin())];
    check(isNear(rest[slope].normal, glm::normalize(glm::vec3(-1.0f, 0.0f, 1.0f))),
          "smoothing rest: the normal of the triangles around a point");
  }

  void checkPasses()
  {
    struct Case {
      float step;
      float reach;
      uint32_t passes;
    };

    constexpr float tiny = std::numeric_limits<float>::denorm_min();
    constexpr float huge = std::numeric_limits<float>::max();

    for (const auto& [step, reach, passes] : std::vector<Case> {
      { 1.0f, 4.0f, 16 },
      { 1.0f, 5.0f, 26 }, // 25 is between two even counts, and goes up
      { 100.0f, 400.0f, 16 }, // The same mesh in other units
      { 1.0f, 1.0f, 2 },
      { 1.01f, 1.0f, 0 },
      { 1.0f, 0.0f, 0 },
      { 0.0f, 1.0f, 0 },
      { 0.0f, 0.0f, 0 },
      { 1.0f, 16.0f, vke::s_maxSmoothingPasses },
      { 1.0f, 17.0f, vke::s_maxSmoothingPasses },
      { tiny, huge, vke::s_maxSmoothingPasses },
      // The figure the reach was chosen on, which looked right with 30
      { 0.00943f, vke::s_smoothingReach, 28 }
    })
    {
      check(vke::countSmoothingPasses(step, reach) == passes,
            "smoothing passes: a step of " + std::to_string(step) + " to " + std::to_string(reach));
    }

    static_assert(vke::s_maxSmoothingPasses % 2 == 0);

    constexpr float nan = std::numeric_limits<float>::quiet_NaN();
    constexpr float infinity = std::numeric_limits<float>::infinity();

    for (const float wrong : { -1.0f, nan, infinity })
    {
      check(throwsError<std::invalid_argument>([wrong] { (void)vke::countSmoothingPasses(wrong, 1.0f); }, "finite"),
            "smoothing passes: refuses a step of " + std::to_string(wrong));
      check(throwsError<std::invalid_argument>([wrong] { (void)vke::countSmoothingPasses(1.0f, wrong); }, "finite"),
            "smoothing passes: refuses a reach of " + std::to_string(wrong));
    }
  }

} // namespace

namespace rigTest {

  void checkSmoothing()
  {
    checkReach();
    checkMesh();
    checkTouching();
    checkNormals();
    checkStep();
    checkOddTriangles();
    checkRest();
    checkPasses();
  }

} // namespace rigTest
