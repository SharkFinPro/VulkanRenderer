// The checks of how often a mesh is smoothed: a bump on sheets of different fineness, smoothed as often as asked for,
// spreads as far on each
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

  std::vector<double> smoothOnce(const Sheet& sheet,
                                 const std::vector<double>& heights)
  {
    std::vector<double> sums(heights.size());
    std::vector<uint32_t> counts(heights.size());

    for (size_t i = 0; i < sheet.indices.size(); ++i)
    {
      const size_t first = i - i % 3;
      const uint32_t vertex = sheet.indices[i];
      sums[vertex] += heights[sheet.indices[first + (i + 1) % 3]] + heights[sheet.indices[first + (i + 2) % 3]];
      counts[vertex] += 2;
    }

    for (size_t i = 0; i < sums.size(); ++i)
    {
      sums[i] /= counts[i];
    }

    return sums;
  }

  // How far from the middle a bump there is after the passes, as a root mean square
  double spreadBump(const Sheet& sheet,
                    const uint32_t passes)
  {
    const size_t middle = sheet.vertices.size() / 2;
    std::vector<double> heights(sheet.vertices.size());
    heights[middle] = 1.0;

    for (uint32_t pass = 0; pass < passes; ++pass)
    {
      heights = smoothOnce(sheet, heights);
    }

    double sum = 0.0;
    double total = 0.0;

    for (size_t i = 0; i < heights.size(); ++i)
    {
      const double distance = glm::length(sheet.vertices[i].pos - sheet.vertices[middle].pos);
      sum += heights[i] * distance * distance;
      total += heights[i];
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
      const float step = vke::measureSmoothingStep(sheet.vertices, sheet.indices);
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
    const float step = vke::measureSmoothingStep(sheet.vertices, sheet.indices);
    const auto isStep = [step](const Sheet& other) {
      return std::abs(vke::measureSmoothingStep(other.vertices, other.indices) - step) < 1e-4f;
    };

    // Sides of 9, 9 and 18 squared
    check(std::abs(step - std::sqrt(12.0f)) < 1e-4f, "smoothing step: the root mean square of the edges");
    check(isStep(splitSheet(sheet)), "smoothing step: splitting vertices does not change it");

    Sheet odd = sheet;
    const auto added = static_cast<uint32_t>(odd.vertices.size());
    odd.vertices.push_back({ .pos = glm::vec3(std::numeric_limits<float>::quiet_NaN()) });
    odd.vertices.push_back({ .pos = glm::vec3(std::numeric_limits<float>::infinity(), 0.0f, 0.0f) });
    odd.indices.insert(odd.indices.end(), { 0, 0, 0, added, added, added, 0, 0, added + 1 });
    check(isStep(odd), "smoothing step: edges without length or place do not count");

    check(vke::measureSmoothingStep(sheet.vertices, {}) == 0.0f, "smoothing step: 0 without triangles");

    const std::vector<uint32_t> partial { 0, 1 };
    const std::vector<uint32_t> outside { 0, 1, added };
    check(throwsError<std::invalid_argument>([&] {
      (void)vke::measureSmoothingStep(sheet.vertices, partial);
    }, "whole triangles"), "smoothing step: refuses part of a triangle");
    check(throwsError<std::invalid_argument>([&] {
      (void)vke::measureSmoothingStep(sheet.vertices, outside);
    }, "no vertex"), "smoothing step: refuses an index past the vertices");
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
    checkStep();
    checkPasses();
  }

} // namespace rigTest
