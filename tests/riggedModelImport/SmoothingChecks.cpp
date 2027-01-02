// The checks of how often a mesh is smoothed: a bump on sheets of different fineness, smoothed as often as asked for,
// spreads as far on each, and of what smoothing knows of a mesh
#include "RigChecks.h"
#include "source/components/assets/objects/RigSmoothing.h"
#include <glm/geometric.hpp>
#include <glm/gtc/constants.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/mat4x4.hpp>
#include <glm/vec3.hpp>
#include <glm/vec4.hpp>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <span>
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

  // The passes themselves, which a smoothed skin has to come out as
  std::vector<glm::vec3> runPasses(const vke::SmoothingMesh& mesh,
                                   std::vector<glm::vec3> positions,
                                   const uint32_t passes)
  {
    for (uint32_t pass = 0; pass < passes; ++pass)
    {
      const std::vector<glm::vec3> from = positions;

      for (size_t point = 0; point < from.size(); ++point)
      {
        const uint32_t first = mesh.firstNeighbors[point];
        const uint32_t count = mesh.firstNeighbors[point + 1] - first;
        glm::vec3 sum(0.0f);

        for (uint32_t i = 0; i < count; ++i)
        {
          sum += from[mesh.neighbors[first + i]];
        }

        positions[point] = sum / static_cast<float>(count);
      }
    }

    return positions;
  }

  // How far from the middle a bump there is after the passes, as a root mean square
  double spreadBump(const Sheet& sheet,
                    const uint32_t passes)
  {
    const vke::SmoothingMesh mesh = makeMesh(sheet);
    const size_t middle = sheet.vertices.size() / 2;
    std::vector<glm::vec3> heights(sheet.vertices.size(), glm::vec3(0.0f));
    heights[middle].z = 1.0f;
    heights = runPasses(mesh, heights, passes);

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
    check(mesh.vertices.size() == plain.vertices.size() + 2 && mesh.neighbors == plain.neighbors,
          "smoothing mesh: triangles without area or place are left out");

    const vke::SmoothedSkin smoothed = vke::makeSmoothedSkin(mesh, odd.vertices,
                                                             std::vector<vke::SkinVertex>(odd.vertices.size()), 4);
    check(std::ranges::all_of(smoothed.points, [](const vke::SmoothedPoint& point) {
      return std::isfinite(glm::length(point.offset));
    }), "smoothed skin: finite beside points that are not");
    check(smoothed.vertices[added] == vke::s_notSmoothed, "smoothed skin: not of a point without neighbors");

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
    check(throwsError<std::invalid_argument>([&] { (void)vke::makeSmoothedSkin(mesh, sheet.vertices, {}, 2); },
                                             "not the mesh's"), "smoothed skin: refuses other vertices");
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
  }

  // Around a tube, the last column of vertices is the first, but for rounding
  void checkRoundedSeam()
  {
    constexpr uint32_t sides = 24;
    constexpr uint32_t rings = 30;
    Sheet tube;

    for (uint32_t i = 0; i < (sides + 1) * rings; ++i)
    {
      const float around = glm::two_pi<float>() * static_cast<float>(i % (sides + 1)) / static_cast<float>(sides);
      tube.vertices.push_back({ .pos = { 0.05f * static_cast<float>(i / (sides + 1)), 1.3f + 0.16f * std::cos(around),
                                         0.16f * std::sin(around) } });
    }

    for (uint32_t i = 0; i < (sides + 1) * (rings - 1); ++i)
    {
      if (i % (sides + 1) < sides)
      {
        tube.indices.insert(tube.indices.end(), { i, i + 1, i + sides + 1 });
      }
    }

    bool apart = false;

    for (uint32_t i = 0; i < tube.vertices.size(); i += sides + 1)
    {
      apart = apart || tube.vertices[i].pos != tube.vertices[i + sides].pos;
    }

    check(apart, "smoothing mesh: the sides of this seam differ by rounding");
    check(makeMesh(tube).vertices.size() == size_t { sides } * rings, "smoothing mesh: and are one all the same");

    // A rounding step is half as long as these edges are, this far from the origin
    Sheet far = makeSheet(10, 0.002f);

    for (vke::Vertex& vertex : far.vertices)
    {
      vertex.pos.x += 10000.0f;
    }

    check(makeMesh(far).vertices.size() == far.vertices.size(),
          "smoothing mesh: vertices stay apart far from the origin");

    Sheet stray = makeSheet(10, 0.01f);
    const auto added = static_cast<uint32_t>(stray.vertices.size());
    stray.vertices.push_back({ .pos = { 1e5f, 0.0f, 0.0f } });
    stray.indices.insert(stray.indices.end(), { 0, 1, added });
    check(makeMesh(stray).vertices.size() == stray.vertices.size(), "smoothing mesh: and beside one that is far off");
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

  constexpr uint16_t s_whole = vke::s_skinWeightOne;

  // Of a ridge, one half that follows each of two joints
  std::vector<vke::SkinVertex> halveSkin(const Sheet& sheet)
  {
    std::vector<vke::SkinVertex> skin;

    for (const vke::Vertex& vertex : sheet.vertices)
    {
      const auto joint = static_cast<uint16_t>(vertex.pos.x < 5.5f ? 1 : 2);
      skin.push_back({ .joints = { joint, 0, 0, 0 }, .weights = { s_whole, 0, 0, 0 } });
    }

    return skin;
  }

  // Where the matrices take a smoothed point, without what the passes took
  glm::vec3 sumParts(const vke::SmoothedSkin& smoothed,
                     const uint32_t point,
                     const std::span<const glm::mat4> matrices)
  {
    glm::vec3 sum(0.0f);

    for (uint32_t i = smoothed.points[point].firstPart; i < smoothed.points[point + 1].firstPart; ++i)
    {
      const vke::SmoothedPart& part = smoothed.parts[i];
      const float weight = static_cast<float>(part.weight) / static_cast<float>(s_whole);
      sum += glm::vec3(matrices[part.joint] * glm::vec4(part.position, weight));
    }

    return sum;
  }

  void checkSmoothedSkin()
  {
    constexpr uint32_t passes = 6;
    const Sheet sheet = splitSheet(makeRidge());
    const std::vector<vke::SkinVertex> skin = halveSkin(sheet);
    const vke::SmoothingMesh mesh = vke::makeSmoothingMesh(sheet.vertices, skin, sheet.indices);
    const vke::SmoothedSkin smoothed = vke::makeSmoothedSkin(mesh, sheet.vertices, skin, passes);
    const std::array matrices { glm::mat4(0.0f), glm::translate(glm::mat4(1.0f), { 0.5f, 0.0f, 1.0f }),
                                glm::rotate(glm::mat4(1.0f), 1.0f, { 0.0f, 1.0f, 0.0f }) };
    const std::array still { glm::mat4(0.0f), glm::mat4(1.0f), glm::mat4(1.0f) };
    std::vector<glm::vec3> posed;

    for (const uint32_t vertex : mesh.vertices)
    {
      posed.emplace_back(matrices[skin[vertex].joints[0]] * glm::vec4(sheet.vertices[vertex].pos, 1.0f));
    }

    posed = runPasses(mesh, posed, passes);

    float fromPasses = 0.0f;
    bool rests = true;
    bool asOne = true;
    size_t count = 0;

    for (size_t i = 0; i < smoothed.vertices.size(); ++i)
    {
      asOne = asOne && smoothed.vertices[i] == smoothed.vertices[mesh.vertices[mesh.points[i]]];

      if (const uint32_t point = smoothed.vertices[i]; point != vke::s_notSmoothed)
      {
        fromPasses = std::max(fromPasses, glm::length(sumParts(smoothed, point, matrices) - posed[mesh.points[i]]));
        rests = rests && isNear(sumParts(smoothed, point, still) + smoothed.points[point].offset,
                                sheet.vertices[i].pos);
        ++count;
      }
    }

    // Small shares that are left out are of points up to 12 away
    check(fromPasses < 12.0f * vke::s_leastSmoothedShare, "smoothed skin: what the passes give on the posed mesh");
    check(rests, "smoothed skin: at rest every vertex stays");
    check(count > 0 && count < smoothed.vertices.size(), "smoothed skin: only near where two joints meet");
    check(asOne, "smoothed skin: the vertices of a point are smoothed as one");
  }

  // A mesh that follows one joint is left alone, but for a vertex of another in it
  void checkOneJoint()
  {
    const Sheet sheet = makeSheet(12, 1.0f);
    std::vector<vke::SkinVertex> skin(sheet.vertices.size(), { .joints = { 3, 0, 0, 0 },
                                                             .weights = { s_whole, 0, 0, 0 } });
    const auto smooth = [&] {
      return vke::makeSmoothedSkin(vke::makeSmoothingMesh(sheet.vertices, skin, sheet.indices), sheet.vertices, skin, 6);
    };

    check(smooth().parts.empty() && smooth().points.size() == 1, "smoothed skin: nothing for one joint");

    const size_t middle = skin.size() / 2;
    skin[middle].joints[0] = 4;
    const vke::SmoothedSkin smoothed = smooth();
    check(smoothed.vertices[middle] != vke::s_notSmoothed, "smoothed skin: a stray vertex is smoothed");

    uint32_t total = 0;
    const uint32_t point = smoothed.vertices[middle];

    for (uint32_t i = smoothed.points[point].firstPart; i < smoothed.points[point + 1].firstPart; ++i)
    {
      total += smoothed.parts[i].weight;
    }

    check(total == s_whole, "smoothed skin: weights add up to one");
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
    checkRoundedSeam();
    checkTouching();
    checkStep();
    checkOddTriangles();
    checkSmoothedSkin();
    checkOneJoint();
    checkPasses();
  }

} // namespace rigTest
