// The levels of detail of models in the cache (ModelLodCache.h): what is read is what would be made, and nothing else is
// ever used
#include "Checks.h"
#include "source/components/assets/objects/ModelLodCache.h"
#include "source/components/pipelines/implementations/vertexInputs/Vertex.h"
#include "source/utilities/JobPool.h"
#include <algorithm>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <iostream>
#include <limits>
#include <memory>
#include <numbers>
#include <thread>
#include <utility>
#include <vector>

namespace {

  using vke::CacheKey;
  using vke::DerivedDataCache;

  struct Geometry {
    std::vector<vke::Vertex> vertices;
    std::vector<uint32_t> indices;
  };

  // A grid of bumps
  Geometry makeGrid(const uint32_t side)
  {
    Geometry geometry;

    for (uint32_t z = 0; z <= side; ++z)
    {
      for (uint32_t x = 0; x <= side; ++x)
      {
        const float u = static_cast<float>(x) / static_cast<float>(side);
        const float v = static_cast<float>(z) / static_cast<float>(side);
        const float turn = 2.0f * std::numbers::pi_v<float>;

        geometry.vertices.push_back({
          .pos = { u, 0.05f * std::sin(u * turn) * std::cos(v * turn), v },
          .normal = { 0.0f, 1.0f, 0.0f },
          .texCoord = { u, v }
        });

        if (x < side && z < side)
        {
          const uint32_t at = z * (side + 1) + x;
          geometry.indices.insert(geometry.indices.end(),
                                  { at, at + side + 1, at + 1, at + 1, at + side + 1, at + side + 2 });
        }
      }
    }

    return geometry;
  }

  bool sameLods(const vke::ModelLods& a,
                const vke::ModelLods& b)
  {
    return a.indices == b.indices && std::ranges::equal(a.levels, b.levels, [](const auto& x, const auto& y) {
      return x.firstIndex == y.firstIndex && x.indexCount == y.indexCount &&
             std::bit_cast<uint32_t>(x.error) == std::bit_cast<uint32_t>(y.error);
    });
  }

  struct LodLoader {
    std::shared_ptr<DerivedDataCache> cache;

    [[nodiscard]] vke::ModelLods load(const Geometry& geometry,
                                      const vke::CancellationToken& cancellation = {}) const
    {
      vke::ModelLods lods = vke::loadModelLods(geometry.vertices, geometry.indices, cache.get(), cancellation);
      check(waitForCache(*cache), "the cache comes to rest");

      return lods;
    }

    [[nodiscard]] bool hits(const Geometry& geometry) const
    {
      const uint64_t before = cache->getStatistics().hits;
      static_cast<void>(load(geometry));

      return cache->getStatistics().hits == before + 1;
    }
  };

  void checkLodKeys(const LodLoader& loader,
                    const Geometry& grid)
  {
    Geometry changed = grid;
    changed.vertices[5].texCoord.x += 0.001f;
    check(!loader.hits(changed) && loader.hits(changed), "a changed vertex is another model");

    changed = grid;
    std::swap(changed.indices[0], changed.indices[1]);
    std::swap(changed.indices[1], changed.indices[2]);
    check(!loader.hits(changed), "so are other indices");

    changed = grid;
    changed.vertices[5].padding1 = 5.0f;
    changed.vertices[7].padding3 = { 1.0f, std::numeric_limits<float>::quiet_NaN() };
    check(loader.hits(changed), "but not what is in the padding");
  }

  // Whole entries of the model's key that hold levels it could not have
  void checkHostileLods(const LodLoader& loader,
                        const Geometry& grid)
  {
    const CacheKey key = vke::modelLodCacheKey(grid.vertices, grid.indices);
    const vke::ModelLods good = vke::generateModelLods(grid.vertices, grid.indices, {});

    const auto accepts = [&](const vke::ModelLods& lods, const size_t vertexCount, const size_t indexCount) {
      vke::cacheLods(*loader.cache, key, vertexCount, indexCount, lods);

      return waitForCache(*loader.cache) &&
             vke::readCachedLods(*loader.cache, key, grid.vertices.size(), grid.indices.size()).has_value();
    };

    const auto acceptsChange = [&](auto&& change) {
      vke::ModelLods lods = good;
      change(lods);

      return accepts(lods, grid.vertices.size(), grid.indices.size());
    };

    check(good.levels.size() > 2 && acceptsChange([](auto&) {}), "the levels are fine before they are changed");
    check(!accepts(good, grid.vertices.size() + 1, grid.indices.size()) &&
          !accepts(good, grid.vertices.size(), grid.indices.size() + 3), "levels of another model's size are not used");
    check(!acceptsChange([&](auto& lods) { lods.indices.back() = static_cast<uint32_t>(grid.vertices.size()); }),
          "nor an index past the vertices");
    check(!acceptsChange([](auto& lods) { lods.levels[1].firstIndex += 3; }), "nor a level that starts elsewhere");
    check(!acceptsChange([](auto& lods) { lods.levels.back().indexCount += 3; }), "nor one past the indices");
    check(!acceptsChange([](auto& lods) { lods.levels.pop_back(); }), "nor indices of no level");
    check(!acceptsChange([](auto& lods) { std::swap(lods.levels[0].error, lods.levels[1].error); }),
          "nor errors that shrink");
    check(!acceptsChange([](auto& lods) { lods.levels[0].error = std::numeric_limits<float>::infinity(); }),
          "nor one that is not finite");
    check(!acceptsChange([](auto& lods) { lods.levels.resize(vke::s_maxModelLods + 1); }), "nor too many levels");
    check(acceptsChange([](auto&) {}), "good ones take their place again");
  }

  // Cancelled while its levels are made, which takes far longer than the wait here
  void checkCancelledLods(const LodLoader& loader)
  {
    const Geometry grid = makeGrid(250);
    const vke::CancellationToken cancellation;
    std::thread canceller([&cancellation] {
      std::this_thread::sleep_for(std::chrono::milliseconds(20));
      cancellation.cancel();
    });

    static_cast<void>(loader.load(grid, cancellation));
    canceller.join();
    check(!loader.cache->find(vke::modelLodCacheKey(grid.vertices, grid.indices)),
          "what a cancelled job made is not stored");
  }

} // namespace

void checkLodCache()
{
  const TestDirectory directory("lods");
  vke::JobPool pool(2);
  const LodLoader loader { openCache(directory.cachePath(), pool) };
  const Geometry grid = makeGrid(64);
  const vke::ModelLods made = vke::generateModelLods(grid.vertices, grid.indices, {});

  check(!made.levels.empty() && sameLods(loader.load(grid), made), "levels are made when there are none");
  check(sameLods(loader.load(grid), made) && loader.cache->getStatistics().hits == 1, "and are the same when read");

  checkLodKeys(loader, grid);
  checkHostileLods(loader, grid);

  Geometry flat = makeGrid(64);
  flat.vertices[9].pos.y = std::numeric_limits<float>::quiet_NaN();
  check(!loader.hits(flat) && loader.hits(flat) && loader.load(flat).levels.empty(),
        "that a model gets no levels is remembered");

  const Geometry small = makeGrid(20);
  check(!loader.hits(small) && !loader.hits(small), "a small model's are not stored");

  checkCancelledLods(loader);
  loader.cache->cancel();
}

void timeLodCache()
{
  const TestDirectory directory("timeLods");
  vke::JobPool pool(4);
  const auto cache = openCache(directory.cachePath(), pool);

  for (const uint32_t side : { 23u, 32u, 100u, 500u })
  {
    const Geometry grid = makeGrid(side);
    const double made = bestOf(3, [&] { static_cast<void>(vke::generateModelLods(grid.vertices, grid.indices, {})); });
    const double hashed = bestOf(5, [&] { static_cast<void>(vke::modelLodCacheKey(grid.vertices, grid.indices)); });

    static_cast<void>(vke::loadModelLods(grid.vertices, grid.indices, cache.get(), {}));
    static_cast<void>(waitForCache(*cache));

    std::cout << grid.indices.size() / 3 << " triangles: made in " << made << " ms, hashed in " << hashed
              << " ms, read and hashed in " << bestOf(5, [&] {
      static_cast<void>(vke::loadModelLods(grid.vertices, grid.indices, cache.get(), {}));
    }) << " ms\n";
  }

  cache->cancel();
}
