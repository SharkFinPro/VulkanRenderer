// The levels of detail of models in the cache (ModelLodCache.h): what is read is what would be made, and nothing else
// is ever used
#include "Checks.h"
#include "source/components/assets/objects/ModelLodCache.h"
#include "source/components/pipelines/implementations/vertexInputs/Vertex.h"
#include "source/utilities/Hash64.h"
#include "source/utilities/JobPool.h"
#include <algorithm>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <iostream>
#include <limits>
#include <memory>
#include <numbers>
#include <system_error>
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
    const bool foundAtOnce = loader.hits(changed);
    const bool foundAgain = loader.hits(changed);
    check(!foundAtOnce, "a changed vertex is another model");
    check(foundAgain, "the changed model is stored in its turn");

    changed = grid;
    std::swap(changed.indices[0], changed.indices[1]);
    std::swap(changed.indices[1], changed.indices[2]);
    check(!loader.hits(changed), "so are other indices");

    changed = grid;
    changed.vertices[5].padding1 = 5.0f;
    changed.vertices[7].padding3 = { 1.0f, std::numeric_limits<float>::quiet_NaN() };
    check(loader.hits(changed), "but not what is in the padding");

    vke::LodPoses poses { { grid.vertices.size(), glm::vec3(1.0f) } };
    const uint64_t plain = vke::modelLodCacheKey(grid.vertices, grid.indices).name;
    const uint64_t posed = vke::modelLodCacheKey(grid.vertices, grid.indices, poses).name;
    poses.front().back().x = 2.0f;
    check(plain != posed && posed != vke::modelLodCacheKey(grid.vertices, grid.indices, poses).name,
          "poses to make them for give other levels");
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

  // An entry that says it has far more indices than a model could, in a file that is as large but takes no room. They
  // must not even get memory: without it the model would go without levels.
  void checkHugeLods(const LodLoader& loader,
                     const Geometry& grid)
  {
#ifndef _WIN32
    constexpr size_t fileBytesAt = 48;
    constexpr size_t indexBytesAt = 64 + 24 + 8;
    constexpr size_t hashAt = 64 + 2 * 24;
    constexpr uint64_t indexBytes = 1ull << 40;

    const CacheKey key = vke::modelLodCacheKey(grid.vertices, grid.indices);
    const auto path = loader.cache->pathOf(key);
    const vke::ModelLods made = loader.load(grid);

    Bytes stored = readFile(path);
    const uint64_t fileBytes = stored.size() - made.indices.size() * sizeof(uint32_t) + indexBytes;
    setNumber(stored, fileBytesAt, fileBytes, 8);
    setNumber(stored, indexBytesAt, indexBytes, 8);
    setNumber(stored, hashAt, vke::Hash64().update(stored.data(), hashAt).digest(), 8);
    writeFile(path, stored);

    std::error_code error;
    std::filesystem::resize_file(path, fileBytes, error);

    // Not every file system has files with holes
    if (error)
    {
      return;
    }

    check(loader.cache->find(key).has_value(), "the header of a huge entry is as it should be");
    check(sameLods(loader.load(grid), made), "a model whose entry is far too large gets its levels");
    check(loader.hits(grid), "and a new entry");
#else
    static_cast<void>(loader);
    static_cast<void>(grid);
#endif
  }

  // What a cancelled job made may lack levels, and then must not be stored. When the other thread gets to cancel is up
  // to the system, so it tries sooner each time until one lacks some, which shows that it was cancelled in between.
  void checkCancelledLods(const LodLoader& loader)
  {
    const size_t levels = vke::generateModelLods(makeGrid(150).vertices, makeGrid(150).indices, {}).levels.size();
    bool cut = false;

    for (uint32_t delay = 16; !cut && delay > 0; delay /= 2)
    {
      Geometry grid = makeGrid(150);
      grid.vertices[5].texCoord.x += 1.0e-4f * static_cast<float>(delay);

      const vke::CancellationToken cancellation;
      std::thread canceller([&cancellation, delay] {
        std::this_thread::sleep_for(std::chrono::milliseconds(delay));
        cancellation.cancel();
      });

      cut = loader.load(grid, cancellation).levels.size() < levels;
      canceller.join();
      check(!cut || !loader.cache->find(vke::modelLodCacheKey(grid.vertices, grid.indices)),
            "what a cancelled job made is not stored");
    }

    const Geometry other = makeGrid(100);
    const vke::CancellationToken cancelled;
    cancelled.cancel();
    check(loader.load(other, cancelled).levels.empty() &&
          !loader.cache->find(vke::modelLodCacheKey(other.vertices, other.indices)),
          "nor is anything for one cancelled before it begins");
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
  checkHugeLods(loader, grid);

  Geometry flat = makeGrid(64);
  flat.vertices[9].pos.y = std::numeric_limits<float>::quiet_NaN();
  const bool flatFoundAtOnce = loader.hits(flat);
  const bool flatFoundAgain = loader.hits(flat);
  check(!flatFoundAtOnce, "a model without levels is looked for first");
  check(flatFoundAgain, "that a model gets no levels is remembered");
  check(loader.load(flat).levels.empty(), "what is remembered is that it has none");

  const Geometry small = makeGrid(20);
  const bool smallFoundAtOnce = loader.hits(small);
  const bool smallFoundAgain = loader.hits(small);
  check(!smallFoundAtOnce, "a small model's are not found");
  check(!smallFoundAgain, "a small model's are not stored");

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
