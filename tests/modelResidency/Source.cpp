#include "Check.h"
#include "components/assets/cache/CacheFile.h"
#include "components/assets/cache/DerivedDataCache.h"
#include "components/assets/objects/ModelImport.h"
#include "components/assets/objects/ModelLodCache.h"
#include "components/assets/objects/ModelSource.h"
#include "components/assets/objects/PackedModelCache.h"
#include "components/assets/objects/RigPose.h"
#include "utilities/JobPool.h"
#include <algorithm>
#include <array>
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
#include <vector>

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

  bool sameVertices(const std::vector<vke::Vertex>& a,
                    const std::vector<vke::Vertex>& b)
  {
    return std::ranges::equal(a, b, [](const vke::Vertex& x, const vke::Vertex& y) {
      return x.pos == y.pos && x.normal == y.normal && x.texCoord == y.texCoord;
    });
  }

  bool same(const vke::PackedModel& a,
            const vke::PackedModel& b)
  {
    return a.finest == b.finest && a.indices == b.indices && sameVertices(a.vertices, b.vertices);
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

  // A glTF accessor of a whole buffer view
  std::string accessor(const int view,
                       const int type,
                       const size_t count,
                       const std::string& shape)
  {
    return R"({"bufferView":)" + std::to_string(view) + R"(,"componentType":)" + std::to_string(type) +
           R"(,"count":)" + std::to_string(count) + R"(,"type":")" + shape + "\"}";
  }

  // Two nodes with the grid as their mesh, the second mirrored; without secondMesh it has none. A clip moves the first
  // for so long that it can only be read at a low sample rate.
  void writeRig(const std::filesystem::path& path,
                const Grid& grid,
                const bool secondMesh)
  {
    std::vector<float> positions;
    std::vector<float> normals;
    std::vector<float> texCoords;

    for (const vke::Vertex& vertex : grid.vertices)
    {
      positions.insert(positions.end(), { vertex.pos.x, vertex.pos.y, vertex.pos.z });
      normals.insert(normals.end(), { vertex.normal.x, vertex.normal.y, vertex.normal.z });
      texCoords.insert(texCoords.end(), { vertex.texCoord.x, vertex.texCoord.y });
    }

    std::ofstream buffer(path.parent_path() / "rig.bin", std::ios::binary | std::ios::trunc);
    std::string views;
    size_t offset = 0;

    const auto append = [&](const void* data, const size_t bytes) {
      buffer.write(static_cast<const char*>(data), static_cast<std::streamsize>(bytes));
      views += std::string(offset > 0 ? "," : "") + R"({"buffer":0,"byteOffset":)" + std::to_string(offset) +
               R"(,"byteLength":)" + std::to_string(bytes) + "}";
      offset += bytes;
    };

    append(positions.data(), positions.size() * sizeof(float));
    append(normals.data(), normals.size() * sizeof(float));
    append(texCoords.data(), texCoords.size() * sizeof(float));
    append(grid.indices.data(), grid.indices.size() * sizeof(uint32_t));

    constexpr std::array<float, 2> times { 0.0f, 70000.0f };
    constexpr std::array<float, 6> moves { 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f };
    append(times.data(), sizeof(times));
    append(moves.data(), sizeof(moves));

    const size_t vertices = grid.vertices.size();
    std::ofstream file(path, std::ios::trunc);
    file << R"({"asset":{"version":"2.0"},"scene":0,"scenes":[{"nodes":[0]}],)"
         << R"("nodes":[{"name":"a","mesh":0,"children":[1]},{"name":"b","scale":[-1,-1,-1])"
         << (secondMesh ? R"(,"mesh":0)" : "") << "}],"
         << R"("meshes":[{"primitives":[{"attributes":{"POSITION":0,"NORMAL":1,"TEXCOORD_0":2},"indices":3}]}],)"
         << R"("buffers":[{"uri":"rig.bin","byteLength":)" << offset << R"(}],"bufferViews":[)" << views
         << R"(],"accessors":[)" << accessor(0, 5126, vertices, "VEC3") << ','
         << accessor(1, 5126, vertices, "VEC3") << ',' << accessor(2, 5126, vertices, "VEC2") << ','
         << accessor(3, 5125, grid.indices.size(), "SCALAR") << ',' << accessor(4, 5126, times.size(), "SCALAR") << ','
         << accessor(5, 5126, moves.size() / 3, "VEC3") << R"(],"animations":[{"samplers":[{"input":4,"output":5}],)"
         << R"("channels":[{"sampler":0,"target":{"node":0,"path":"translation"}}]}]})";
  }

  // A part of a rigged model file, as loadRiggedModel has it
  Setup loadPart(const std::string& path,
                 const size_t part,
                 std::shared_ptr<vke::DerivedDataCache> cache)
  {
    const vke::RiggedModelFile file = vke::readRiggedModelFile(path.c_str(), s_upright, 0.01f);
    const vke::ModelFile partFile = vke::rigPartFile(file, part, vke::resolveRestPose(file.bones));

    Setup setup;
    setup.geometry = partFile.geometry;
    setup.source = { .geometry = setup.geometry, .path = partFile.path, .orientation = partFile.orientation,
                     .rigBone = partFile.rigBone, .cache = std::move(cache) };
    setup.made = vke::makeLevels(setup.source, {});
    setup.source.contentName = setup.made.contentName;

    return setup;
  }

  // What the model does once the cache said how its write went
  vke::ReleasedSource settle(Setup& setup)
  {
    // Kept for what the checks compare with
    vke::MadeLevels made = setup.made;
    vke::SourceHold hold = vke::settleSource(setup.source, made);

    return vke::releaseSource(setup.source, hold, false);
  }

  // Changes a byte of a file, so far from its end
  void damage(const std::filesystem::path& path,
              const std::streamoff fromEnd)
  {
    std::fstream file(path, std::ios::binary | std::ios::in | std::ios::out);
    file.seekg(fromEnd, std::ios::end);
    const int last = file.get();
    file.seekp(fromEnd, std::ios::end);
    file.put(static_cast<char>(last ^ 1));
  }

  // The entry is there already
  void checkDamaged(const Setup& setup)
  {
    const vke::CacheKey key = vke::packedModelCacheKey(setup.source.contentName);
    // In the indices of the finest level, before the numbers of the vertices
    damage(setup.source.cache->pathOf(key), -1 - static_cast<std::streamoff>(setup.geometry->vertices.size() * 4));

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
    check(setup.made.packed, "and its geometry can go");
    check(setup.givesAll(), "its levels come from the geometry while it is there");

    check(waitForCache(*cache), "the cache comes to rest");
    check(setup.made.receipt->getState() == vke::CacheReceipt::State::stored, "and says that it has the model");
    check(settle(setup).geometry == setup.geometry, "so the geometry goes");
    check(!setup.source.geometry && !setup.source.lods, "with the levels");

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
    check(!vke::readCachedGeometry(*cache, vke::packedModelCacheKey(setup.source.contentName), other),
          "nor for the geometry");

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
    check(waitForCache(*cache), "the cache comes to rest again");
    static_cast<void>(settle(setup));

    std::filesystem::remove(path);
    check(setup.givesAll(), "with the file gone the cache is enough");

    const std::shared_ptr<const vke::ModelGeometry> geometry = vke::loadGeometry(setup.source);
    check(geometry->indices == setup.geometry->indices, "for the geometry too, its indices as they were");
    check(sameVertices(geometry->vertices, setup.geometry->vertices), "and its vertices, unused ones included");

    cache->clear();
    check(waitForCache(*cache), "and is cleared again");
    check(setup.fails(), "without both it says so");

    writeObj(path, makeGrid(41));
    check(setup.fails(), "and another model in the file is not taken for it");
  }

  [[nodiscard]] bool readsAgain(const Setup& setup)
  {
    try
    {
      const auto geometry = vke::loadGeometry(setup.source);

      return geometry->indices == setup.geometry->indices &&
             sameVertices(geometry->vertices, setup.geometry->vertices);
    }
    catch (const std::runtime_error&)
    {
      return false;
    }
  }

  // A part lets go of its geometry as any model of a file, and reads its own part again
  void checkRigParts(const std::filesystem::path& directory,
                     const std::shared_ptr<vke::DerivedDataCache>& cache)
  {
    const std::filesystem::path path = directory / "rig.gltf";
    writeRig(path, makeGrid(40), true);

    Setup plain = loadPart(path.string(), 0, cache);
    Setup mirrored = loadPart(path.string(), 1, cache);
    check(plain.made.packed && mirrored.made.packed, "a rig part's geometry can go");
    check(plain.source.contentName != mirrored.source.contentName, "the mirrored part is a reflected copy");
    check(waitForCache(*cache), "the cache takes the parts");
    check(settle(plain).geometry && settle(mirrored).geometry, "so their geometry goes");

    cache->clear();
    check(waitForCache(*cache), "and is cleared");
    check(readsAgain(plain), "a part is read again from the file");
    check(readsAgain(mirrored), "a mirrored part too, reflected");
    check(mirrored.givesAll(), "and so are its levels");
    check(waitForCache(*cache), "which are stored");

    writeRig(path, makeGrid(40), false);
    cache->clear();
    check(waitForCache(*cache), "and cleared again");
    check(readsAgain(plain), "a part that the file still has is read");
    check(!readsAgain(mirrored), "one whose bone is gone is not");
    check(mirrored.fails(), "nor are its levels");
  }

  // Everything the source has to keep where nothing else would have it
  void checkMemory()
  {
    const Grid grid = makeGrid(64);

    Setup setup;
    setup.geometry = std::make_shared<const vke::ModelGeometry>(vke::ModelGeometry { grid.vertices, grid.indices });
    setup.source.geometry = setup.geometry;
    setup.made = vke::makeLevels(setup.source, {});
    check(!setup.made.packed, "a model made in memory keeps its geometry");
    check(setup.givesAll(), "and makes its levels again without a cache");

    setup.source.lods = std::make_shared<const vke::ModelLods>(setup.made.lods);
    check(setup.givesAll(), "or takes those it kept");
  }

  // A write that has not happened yet: with the file gone, only what the source kept can give the levels
  void checkPendingWrite(const std::string& path,
                         const std::filesystem::path& directory)
  {
    vke::JobPool pool(1);
    vke::CancellationToken release;

    const auto cache = vke::DerivedDataCache::create(directory, 1ull << 30, pool, 0);
    check(cache != nullptr && waitForCache(*cache), "a cache opens for what waits");

    pool.submit(vke::Job([release] {
      while (!release.isCancelled())
      {
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
      }
    }), 1);

    Setup setup = loadFile(path, cache);
    std::filesystem::remove(path);

    check(setup.made.receipt->getState() == vke::CacheReceipt::State::waiting, "the cache does not have it yet");
    check(settle(setup).geometry == nullptr, "so the geometry stays");
    check(setup.givesAll(), "and gives the levels");
    check(cache->getStatistics().hits == 0, "without the cache");

    release.cancel();
    check(waitForCache(*cache), "which gets it later");
    check(setup.made.receipt->getState() == vke::CacheReceipt::State::stored, "and says so");
    cache->cancel();
  }

  // One that never happens
  void checkDroppedWrite(const std::string& path,
                         const std::filesystem::path& directory)
  {
    vke::JobPool pool(1);
    // More has to stay free than any disk has
    const auto cache = vke::DerivedDataCache::create(directory, 1ull << 30, pool, 1ull << 62);
    check(cache != nullptr, "a cache opens on a full disk");

    Setup setup = loadFile(path, cache);
    std::filesystem::remove(path);

    check(waitForCache(*cache), "it has nothing left to do");
    check(setup.made.receipt->getState() == vke::CacheReceipt::State::dropped, "and says that it dropped the model");
    check(settle(setup).geometry == nullptr, "whose geometry stays then too");
    check(setup.givesAll(), "and gives the levels for good");
    cache->cancel();
  }

  // The working directory may be another when the file is read again
  void checkPaths()
  {
    const std::string absolute = vke::absoluteModelPath("models/tree.obj");
    const std::string expected = (std::filesystem::current_path() / "models" / "tree.obj").string();

    check(std::filesystem::path(absolute) == std::filesystem::path(expected), "a model's path is made absolute");
    check(vke::absoluteModelPath(absolute) == absolute, "and stays so");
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
    checkRigParts(directory.path(), cache);
    cache->cancel();
  }

  writeObj(path, makeGrid(40));
  checkPendingWrite(path, directory.path() / "pending");
  writeObj(path, makeGrid(40));
  checkDroppedWrite(path, directory.path() / "dropped");

  checkMemory();
  checkPaths();
}
