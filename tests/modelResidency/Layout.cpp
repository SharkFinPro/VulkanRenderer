#include "Check.h"
#include "components/assets/objects/ModelLevels.h"
#include "components/assets/objects/ModelLod.h"
#include "components/assets/objects/PackedModelCache.h"
#include "utilities/DemandAlerts.h"
#include "utilities/GeometryDemand.h"
#include "utilities/JobPool.h"
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace {

  bool sameVertex(const vke::Vertex& a,
                  const vke::Vertex& b)
  {
    return a.pos == b.pos && a.normal == b.normal && a.texCoord == b.texCoord;
  }

  std::span<const uint32_t> levelIndices(const Grid& grid,
                                         const vke::ModelLods& lods,
                                         const uint32_t level)
  {
    if (level == 0)
    {
      return grid.indices;
    }

    return std::span(lods.indices).subspan(lods.levels[level - 1].firstIndex, lods.levels[level - 1].indexCount);
  }

  // Whether a level drawn from the packed arrays is the triangles it was made of, in their order
  bool drawsLevel(const Grid& grid,
                  const vke::ModelLods& lods,
                  const std::vector<vke::ModelLevel>& levels,
                  const vke::PackedModel& packed,
                  const uint32_t level)
  {
    const auto expected = levelIndices(grid, lods, level);
    const auto drawn = std::span(packed.indices).subspan(vke::firstPackedIndex(levels, level), levels[level].indexCount);

    return std::ranges::equal(expected, drawn, [&](const uint32_t from, const uint32_t to) {
      return to < packed.vertices.size() && sameVertex(grid.vertices[from], packed.vertices[to]);
    });
  }

  struct Packing {
    Grid grid = makeGrid(120);
    vke::ModelLods lods = vke::generateModelLods(grid.vertices, grid.indices, {});
    std::vector<vke::ModelLevel> levels = vke::describeLevels(grid.vertices.size(), grid.indices, lods);
    vke::PackedModel all = vke::packModel(grid.vertices, grid.indices, lods, 0);
  };

  // With the levels from finest on
  void checkPacked(const Packing& packing,
                   const uint32_t finest)
  {
    const auto& [grid, lods, levels, all] = packing;
    const std::string from = " (from level " + std::to_string(finest) + ")";
    const vke::PackedModel packed = vke::packModel(grid.vertices, grid.indices, lods, finest);
    bool draws = true;

    for (uint32_t level = finest; level < levels.size(); ++level)
    {
      draws = draws && drawsLevel(grid, lods, levels, packed, level);
    }

    check(draws, "the levels there are draw the same triangles in the same order" + from);

    const uint64_t bytes = packed.vertices.size() * sizeof(vke::Vertex) + packed.indices.size() * sizeof(uint32_t);
    check(packed.vertices.size() == levels[finest].vertexCount, "the vertex count is known without packing" + from);
    check(bytes == vke::packedBytes(levels, finest), "and so is the size" + from);

    vke::PackedModel trimmed = all;
    vke::trimPackedModel(trimmed, levels, finest);
    check(trimmed.finest == finest, "all levels can be trimmed" + from);
    check(trimmed.indices == packed.indices && std::ranges::equal(trimmed.vertices, packed.vertices, sameVertex),
          "to the beginning of what there was" + from);
  }

  void checkPacking()
  {
    const Packing packing;
    check(packing.levels.size() == packing.lods.levels.size() + 1, "the model itself is a level");
    check(packing.levels.size() >= 4, "the grid has more");
    check(packing.all.vertices.size() == packing.grid.vertices.size(),
          "with all levels every vertex is there, used or not");

    for (uint32_t finest = 0; finest < packing.levels.size(); ++finest)
    {
      checkPacked(packing, finest);
    }

    for (uint32_t finest = 1; finest < packing.levels.size(); ++finest)
    {
      const uint64_t bytes = vke::packedBytes(packing.levels, finest);
      const uint64_t finerBytes = vke::packedBytes(packing.levels, finest - 1);
      check(bytes * 10 < finerBytes * 7, "each level left out saves about half");
    }
  }

  std::vector<vke::ModelLevel> levelsOf(const std::vector<uint32_t>& triangles)
  {
    std::vector<vke::ModelLevel> levels;

    for (const uint32_t count : triangles)
    {
      levels.push_back({ .vertexCount = count, .indexCount = count * 3 });
    }

    return levels;
  }

  void checkFloor()
  {
    check(vke::floorLevel(levelsOf({ 100'000 })) == 0, "a model without coarser levels stays");
    check(vke::floorLevel(levelsOf({ 100'000, 50'000, 25'000 })) == 2, "the coarsest level stays however large");
    check(vke::floorLevel(levelsOf({ 8000, 4000, 2000, 1000, 500 })) == 2, "and so do all small ones");
    check(vke::floorLevel(levelsOf({ 2000, 1000 })) == 0, "a small model stays whole");
  }

  void checkKept()
  {
    check(!vke::keepsGeometry(true, true, 2048), "a large model from a file lets go of its geometry");
    check(vke::keepsGeometry(false, true, 1'000'000), "one made in memory does not");
    check(vke::keepsGeometry(true, false, 1'000'000), "nor one without a cache");
    check(vke::keepsGeometry(true, true, 2047), "nor one that the cache does not store");
  }

} // namespace

void checkLayout()
{
  checkPacking();
  checkFloor();
  checkKept();
}

void checkDemand()
{
  vke::DemandAlerts alerts;
  alerts.reserve(4);

  vke::GeometryDemand demand;
  demand.alerts = &alerts;
  demand.alertIndex = 3;
  demand.alertBelow = 2;

  check(demand.demandedLevels(6) == 0, "what nothing draws needs no level");

  demand.note(4, false);
  demand.note(2, true);
  demand.note(5, false);
  check(demand.finestLevel == 2 && demand.demandedLevels(6) == 4, "the finest level any object is drawn with counts");
  check(demand.seen, "and one view is enough");
  check(alerts.first(4).empty(), "what is there already alerts nobody");

  demand.note(1, true);
  demand.note(0, true);
  check(alerts.first(4).size() == 1 && alerts.first(4)[0] == 3, "a finer one does, once");

  const vke::GeometryDemand taken = demand.take();
  check(taken.demandedLevels(6) == 6 && taken.seen, "it is taken whole");
  check(demand.demandedLevels(6) == 0 && !demand.seen, "and starts over");

  check(vke::drawnLevel(3, 1) == 3, "a level that is there is drawn");
  check(vke::drawnLevel(1, 3) == 3, "and the nearest coarser one for one that is not");
  check(vke::tracedLodError(0.5f, 0.25f) == 0.75f, "a drawn and a traced level can be off in opposite directions");
}
