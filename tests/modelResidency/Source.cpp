#include "Check.h"
#include "components/assets/cache/CacheFile.h"
#include "components/assets/cache/DerivedDataCache.h"
#include "components/assets/objects/ModelImport.h"
#include "components/assets/objects/ModelLodCache.h"
#include "components/assets/objects/ModelSource.h"
#include "components/assets/objects/PackedModelCache.h"
#include "utilities/JobPool.h"
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <ios>
#include <memory>
#include <stdexcept>
#include <string>
#include <system_error>
#include <thread>
#include <utility>

namespace {

  constexpr glm::quat s_upright { 1.0f, 0.0f, 0.0f, 0.0f };

  // Deleted when this goes
  class Directory {
  public:
    Directory()
      : m_path(std::filesystem::temp_directory_path() /
               ("vke-modelResidency-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count())))
    {
      std::filesystem::create_directories(m_path);
    }

    ~Directory()
    {
      std::error_code error;
      std::filesystem::remove_all(m_path, error);
    }

    Directory(const Directory&) = delete;
    Directory& operator=(const Directory&) = delete;

    [[nodiscard]] const std::filesystem::path& path() const
    {
      return m_path;
    }

  private:
    std::filesystem::path m_path;
  };

  void writeObj(const std::string& path,
                const Grid& grid)
  {
    std::ofstream file(path, std::ios::trunc);
    file.precision(9);

    for (const vke::Vertex& vertex : grid.vertices)
    {
      file << "v " << vertex.pos.x << ' ' << vertex.pos.y << ' ' << vertex.pos.z << '\n';
    }

    for (size_t i = 0; i < grid.indices.size(); i += 3)
    {
      file << "f " << grid.indices[i] + 1 << ' ' << grid.indices[i + 1] + 1 << ' ' << grid.indices[i + 2] + 1 << '\n';
    }
  }

  bool waitForCache(const vke::DerivedDataCache& cache)
  {
    for (int i = 0; i < 5000 && cache.getStatistics().busy; ++i)
    {
      std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }

    return !cache.getStatistics().busy;
  }

  bool same(const vke::PackedModel& a,
            const vke::PackedModel& b)
  {
    return a.finest == b.finest && a.indices == b.indices &&
           std::ranges::equal(a.vertices, b.vertices, [](const vke::Vertex& x, const vke::Vertex& y) {
             return x.pos == y.pos && x.normal == y.normal && x.texCoord == y.texCoord;
           });
  }

  // A source as Model has it, and what it must give whichever way
  struct Setup {
    vke::ModelSource source;
    vke::MadeLevels made;
    std::shared_ptr<const vke::ModelGeometry> geometry;

    [[nodiscard]] vke::PackedModel expected(const uint32_t finest) const
    {
      return vke::packModel(geometry->vertices, geometry->indices, made.lods, finest);
    }

    // Whether all levels come out as they were made, however many are left out
    [[nodiscard]] bool givesAll() const
    {
      for (uint32_t finest = 0; finest < made.levels.size(); ++finest)
      {
        if (!same(vke::loadPackedModel(source, made.levels, finest, {}), expected(finest)))
        {
          return false;
        }
      }

      return true;
    }

    [[nodiscard]] bool fails() const
    {
      try
      {
        static_cast<void>(vke::loadPackedModel(source, made.levels, 1, {}));
      }
      catch (const std::runtime_error&)
      {
        return true;
      }

      return false;
    }
  };

  Setup loadFile(const std::string& path,
                 std::shared_ptr<vke::DerivedDataCache> cache)
  {
    vke::ImportedModel imported = vke::importModel(path, s_upright);

    Setup setup;
    setup.geometry = std::make_shared<const vke::ModelGeometry>(vke::ModelGeometry {
      .vertices = std::move(imported.vertices),
      .indices = std::move(imported.indices)
    });
    setup.source = { .geometry = setup.geometry, .path = path, .orientation = s_upright, .cache = std::move(cache) };
    setup.made = vke::makeLevels(setup.source, {});
    setup.source.contentName = setup.made.contentName;

    return setup;
  }

  // Changes the last byte of a file, which is in the finest level
  void damage(const std::filesystem::path& path)
  {
    std::fstream file(path, std::ios::binary | std::ios::in | std::ios::out);
    file.seekg(-1, std::ios::end);
    const int last = file.get();
    file.seekp(-1, std::ios::end);
    file.put(static_cast<char>(last ^ 1));
  }

  // The entry is there already
  void checkDamaged(const Setup& setup)
  {
    const vke::CacheKey key = vke::packedModelCacheKey(setup.source.contentName);
    damage(setup.source.cache->pathOf(key));

    const bool whole = vke::readPackedModel(*setup.source.cache, key, setup.made.levels, 0).has_value();
    check(!whole, "a damaged entry is not used");

    // One load only: on Windows an entry that is read at that moment is not replaced
    check(same(vke::loadPackedModel(setup.source, setup.made.levels, 0, {}), setup.expected(0)), "but the file is");
    check(waitForCache(*setup.source.cache), "and the entry is made again");
    check(vke::readPackedModel(*setup.source.cache, key, setup.made.levels, 0).has_value(), "whole");
  }

  void checkFile(const std::string& path,
                 const std::shared_ptr<vke::DerivedDataCache>& cache)
  {
    Setup setup = loadFile(path, cache);

    check(setup.made.levels.size() >= 4, "the model of the file has levels");
    check(setup.made.stored, "and its geometry can go");
    check(setup.givesAll(), "its levels come from the geometry while it is there");

    setup.source.geometry.reset();
    check(waitForCache(*cache), "the cache comes to rest");

    const uint64_t hits = cache->getStatistics().hits;
    check(setup.givesAll(), "then from the cache");
    check(cache->getStatistics().hits == hits + setup.made.levels.size(), "all of them");

    const uint64_t before = cache->getStatistics().bytesRead;
    static_cast<void>(vke::loadPackedModel(setup.source, setup.made.levels, 2, {}));
    check((cache->getStatistics().bytesRead - before) * 2 < vke::packedBytes(setup.made.levels, 0),
          "a coarse one without reading the finer ones");

    cache->clear();
    check(waitForCache(*cache), "a cleared cache comes to rest");
    check(setup.givesAll(), "without it they are made of the file again");
    check(waitForCache(*cache), "which is stored");
    check(vke::readPackedModel(*cache, vke::packedModelCacheKey(setup.source.contentName), setup.made.levels, 0)
            .has_value(), "for the next time");

    auto other = setup.made.levels;
    other[1].indexCount -= 3;
    check(!vke::readPackedModel(*cache, vke::packedModelCacheKey(setup.source.contentName), other, 0),
          "an entry with other levels is not used");

    checkDamaged(setup);

    vke::CancellationToken cancelled;
    cancelled.cancel();
    check(vke::loadPackedModel(setup.source, setup.made.levels, 0, cancelled).vertices.empty(),
          "a cancelled job gives nothing");
  }

  void checkLostFile(const std::string& path,
                     const std::shared_ptr<vke::DerivedDataCache>& cache)
  {
    Setup setup = loadFile(path, cache);
    setup.source.geometry.reset();
    check(waitForCache(*cache), "the cache comes to rest again");

    std::filesystem::remove(path);
    check(setup.givesAll(), "with the file gone the cache is enough");

    cache->clear();
    check(waitForCache(*cache), "and is cleared again");
    check(setup.fails(), "without both it says so");

    writeObj(path, makeGrid(41));
    check(setup.fails(), "and another model in the file is not taken for it");
  }

  // Everything the source has to keep where nothing else would have it
  void checkMemory()
  {
    const Grid grid = makeGrid(64);

    Setup setup;
    setup.geometry = std::make_shared<const vke::ModelGeometry>(vke::ModelGeometry { grid.vertices, grid.indices });
    setup.source.geometry = setup.geometry;
    setup.made = vke::makeLevels(setup.source, {});
    check(!setup.made.stored, "a model made in memory keeps its geometry");
    check(setup.givesAll(), "and makes its levels again without a cache");

    setup.source.lods = std::make_shared<const vke::ModelLods>(setup.made.lods);
    check(setup.givesAll(), "or takes those it kept");
  }

} // namespace

void checkSources()
{
  const Directory directory;
  const std::string path = (directory.path() / "grid.obj").string();
  writeObj(path, makeGrid(40));

  vke::JobPool pool(2);
  const auto cache = vke::DerivedDataCache::create(directory.path() / "cache", 1ull << 30, pool, 0);

  check(cache != nullptr, "the cache opens");

  if (cache)
  {
    checkFile(path, cache);
    checkLostFile(path, cache);
    cache->cancel();
  }

  checkMemory();
}
