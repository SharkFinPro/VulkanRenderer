// The mip levels of textures in the cache (MipCache.h): what is read is what would be made, and nothing else is ever
// used
#include "Checks.h"
#include "source/components/assets/textures/MipCache.h"
#include "source/components/assets/textures/MipChain.h"
#include "source/utilities/JobPool.h"
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <iostream>
#include <memory>
#include <optional>
#include <random>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace {

  using vke::CacheKey;
  using vke::DerivedDataCache;
  using vke::MipChain;
  using vke::MipEncoding;

  // An uncompressed TGA with alpha, of random texels
  Bytes makeTga(const uint32_t width,
                const uint32_t height,
                const uint32_t seed)
  {
    Bytes bytes { 0, 0, 2, 0, 0, 0, 0, 0, 0, 0, 0, 0,
                  static_cast<unsigned char>(width & 0xff), static_cast<unsigned char>(width >> 8),
                  static_cast<unsigned char>(height & 0xff), static_cast<unsigned char>(height >> 8), 32, 8 };
    std::mt19937 random(seed);

    for (size_t i = 0; i < static_cast<size_t>(width) * height * 4; ++i)
    {
      bytes.push_back(static_cast<unsigned char>(random()));
    }

    return bytes;
  }

  // Whether the chain has all levels from its finest to one coarser than the last count, with the texels of whole
  bool matches(const MipChain& chain,
               const MipChain& whole,
               const uint32_t finest,
               const uint32_t count)
  {
    bool same = !chain.empty() && chain.getWidth() == whole.getWidth() && chain.getHeight() == whole.getHeight() &&
                chain.getFinestLevel() == finest;

    for (uint32_t level = finest; same && level < finest + count; ++level)
    {
      same = std::memcmp(chain.getLevel(level), whole.getLevel(level),
                         static_cast<size_t>(vke::mipLevelBytes(whole.getWidth(), whole.getHeight(), level))) == 0;
    }

    return same;
  }

  template <typename F>
  bool throws(F&& call)
  {
    try
    {
      call();
    }
    catch (const std::runtime_error&)
    {
      return true;
    }

    return false;
  }

  struct Loader {
    std::shared_ptr<DerivedDataCache> cache;
    std::string path;

    [[nodiscard]] MipChain load(const vke::MipsNeeded& needed = {},
                                const MipEncoding encoding = MipEncoding::linear) const
    {
      MipChain chain = vke::loadMipChain({ .path = path, .cache = cache }, 4096, encoding, { .needed = needed });
      check(waitForCache(*cache), "the cache comes to rest");

      return chain;
    }

    // Whether loading it finds it in the cache
    [[nodiscard]] bool hits() const
    {
      const uint64_t before = cache->getStatistics().hits;
      static_cast<void>(load());

      return cache->getStatistics().hits == before + 1;
    }
  };

  void checkSameTexels(const TestDirectory& directory,
                       vke::JobPool& pool)
  {
    bool same = true;
    bool found = true;

    for (const auto& [width, height] : { std::pair { 256u, 256u }, std::pair { 612u, 203u }, std::pair { 129u, 511u },
                                         std::pair { 4096u, 5u } })
    {
      for (const MipEncoding encoding : { MipEncoding::linear, MipEncoding::srgb })
      {
        const auto path = directory.path() / (std::to_string(width) + "x" + std::to_string(height) + ".tga");
        writeFile(path, makeTga(width, height, width));

        const Loader loader { openCache(directory.cachePath() / "same", pool), path.string() };
        const MipChain whole = vke::loadMipChain({ .path = loader.path }, 4096, encoding);
        const uint32_t levels = whole.getLevelCount();

        same = same && matches(loader.load({}, encoding), whole, 0, levels);
        found = found && loader.cache->getStatistics().hits == 0;
        same = same && matches(loader.load({}, encoding), whole, 0, levels);
        found = found && loader.cache->getStatistics().hits == 1;
        loader.cache->cancel();
      }
    }

    check(same, "a stored chain has the texels of one that is made");
    check(found, "and is found from the second time on, by its encoding");
  }

  void checkPartialReads(const TestDirectory& directory,
                         vke::JobPool& pool)
  {
    const auto path = directory.path() / "partial.tga";
    writeFile(path, makeTga(1000, 700, 1));

    const Loader loader { openCache(directory.cachePath() / "partialCache", pool), path.string() };
    const MipChain whole = loader.load();
    const uint32_t levels = whole.getLevelCount();
    const uint32_t floor = vke::mipFloorCount(1000, 700);
    bool same = true;
    bool least = true;

    for (uint32_t count = 0; count <= levels + 1; ++count)
    {
      for (uint32_t resident = 0; resident < std::max(count, 1u); ++resident)
      {
        const uint64_t before = loader.cache->getStatistics().bytesRead;
        const MipChain chain = loader.load({ .levels = count, .resident = resident });
        const uint32_t held = std::clamp(count, floor, levels);
        const uint32_t kept = std::min(resident, held - 1);
        const uint64_t bytes = vke::mipTailBytes(1000, 700, held) - vke::mipTailBytes(1000, 700, kept);

        same = same && matches(chain, whole, levels - held, held - kept);
        least = least && chain.byteCount() == bytes &&
                loader.cache->getStatistics().bytesRead - before < bytes + 1024;
      }
    }

    check(same, "any levels in a row are read as they were made");
    check(least, "and no more than these and the header are read");
    check(matches(loader.load({ .levels = 0 }), whole, levels - floor, floor), "the floor is always among them");
    loader.cache->cancel();
  }

  void checkMipDamage(const TestDirectory& directory,
                      vke::JobPool& pool)
  {
    const auto path = directory.path() / "damaged.tga";
    writeFile(path, makeTga(256, 200, 2));

    const Loader loader { openCache(directory.cachePath() / "damagedCache", pool), path.string() };
    const MipChain whole = loader.load();
    const std::optional<CacheKey> key = vke::mipCacheKey(loader.path, MipEncoding::linear);
    const auto entry = loader.cache->pathOf(*key);
    const Bytes stored = readFile(entry);
    bool same = true;

    for (const size_t at : { size_t { 3 }, size_t { 70 }, stored.size() / 2, stored.size() - 1 })
    {
      Bytes damaged = stored;
      damaged[at] ^= 4;
      writeFile(entry, damaged);

      same = same && matches(loader.load(), whole, 0, whole.getLevelCount()) && readFile(entry) == stored;
    }

    check(same, "a damaged entry is made again, and replaced");

    // The levels a floor needs come before the damage
    Bytes damaged = stored;
    damaged.back() ^= 4;
    writeFile(entry, damaged);
    const uint64_t hits = loader.cache->getStatistics().hits;
    check(!loader.load({ .levels = 0 }).empty() && loader.cache->getStatistics().hits == hits + 1,
          "damage in levels that are not needed does not matter");
    loader.cache->cancel();
  }

  // Whole entries of the file's key that are no chains of this kind
  void checkHostileMips(const TestDirectory& directory,
                        vke::JobPool& pool)
  {
    const auto path = directory.path() / "hostile.tga";
    writeFile(path, makeTga(256, 200, 2));

    const std::optional<CacheKey> key = vke::mipCacheKey(path.string(), MipEncoding::linear);
    const auto cache = openCache(directory.cachePath() / "hostileCache", pool);
    const std::vector<Bytes> sections(9, Bytes(4));
    const auto store = [&](const vke::CacheInfo& info) {
      vke::CacheEntry other { .key = *key, .info = info, .sections = {}, .owner = {} };

      for (const Bytes& section : sections)
      {
        other.sections.emplace_back(section);
      }

      return vke::writeCacheFile(cache->pathOf(*key), other, {}) == vke::CacheWriteResult::written &&
             vke::readCachedMips(*cache, *key, 4096, {}).empty();
    };

    check(store({ 256, 200, 9, 0 }) && store({ 256, 200, 9, 1 }) && store({ 0, 0, 9, 0 }) &&
          store({ 0xFFFFFFFF, 0xFFFFFFFF, 32, 0 }) && store({ 256, 200, 0xFFFFFFFF, 0 }),
          "an entry whose sections are not the levels it names is not used");
    cache->cancel();
  }

  void checkChangedSource(const TestDirectory& directory,
                          vke::JobPool& pool)
  {
    const auto path = directory.path() / "changed.tga";
    writeFile(path, makeTga(200, 200, 3));
    const auto time = std::filesystem::last_write_time(path);

    const Loader loader { openCache(directory.cachePath() / "changedCache", pool), path.string() };
    static_cast<void>(loader.load());
    check(loader.hits(), "an unchanged file is found");

    writeFile(path, makeTga(200, 200, 4));
    std::filesystem::last_write_time(path, time + std::chrono::seconds(1));
    const MipChain changed = vke::loadMipChain({ .path = loader.path }, 4096, MipEncoding::linear);
    check(matches(loader.load(), changed, 0, changed.getLevelCount()), "one written again is not taken for the old one");
    check(loader.hits(), "and found from then on");

    std::filesystem::last_write_time(path, time + std::chrono::seconds(2));
    check(!loader.hits() && loader.hits(), "one that was only touched is read once more");

    // The one change that size and time do not show: the documented limit of not reading the file
    writeFile(path, makeTga(200, 200, 5));
    std::filesystem::last_write_time(path, time + std::chrono::seconds(2));
    check(loader.hits() && matches(loader.load(), changed, 0, changed.getLevelCount()),
          "one replaced with its size and time kept is not noticed");

    writeFile(path, makeTga(200, 201, 5));
    check(throws([&] {
      static_cast<void>(vke::loadMipChain({ .path = loader.path, .width = 200, .height = 200, .cache = loader.cache },
                                          4096, MipEncoding::linear));
    }), "another size than before is refused");
    static_cast<void>(loader.load());
    check(throws([&] {
      static_cast<void>(vke::loadMipChain({ .path = loader.path, .width = 200, .height = 200, .cache = loader.cache },
                                          4096, MipEncoding::linear));
    }), "from the cache too");
    check(throws([&] {
      static_cast<void>(vke::loadMipChain({ .path = loader.path, .cache = loader.cache }, 200, MipEncoding::linear));
    }), "as is one the device does not allow");

    std::filesystem::remove(path);
    check(throws([&] { static_cast<void>(loader.load()); }), "and a file that is gone");
    loader.cache->cancel();
  }

  void checkSmallImage(const TestDirectory& directory,
                       vke::JobPool& pool)
  {
    const auto path = directory.path() / "small.tga";
    writeFile(path, makeTga(16, 16, 3));

    const Loader loader { openCache(directory.cachePath() / "smallCache", pool), path.string() };
    static_cast<void>(loader.load());
    check(std::filesystem::is_empty(directory.cachePath() / "smallCache") && loader.cache->getStatistics().misses == 0,
          "a small image is not stored");
    loader.cache->cancel();
  }

} // namespace

void checkMipCache()
{
  const TestDirectory directory("mips");
  vke::JobPool pool(2);

  checkSameTexels(directory, pool);
  checkPartialReads(directory, pool);
  checkMipDamage(directory, pool);
  checkHostileMips(directory, pool);
  checkChangedSource(directory, pool);
  checkSmallImage(directory, pool);
}

void timeMipCache()
{
  const TestDirectory directory("timeMips");
  vke::JobPool pool(4);
  const auto cache = openCache(directory.cachePath(), pool);

  for (const uint32_t size : { 64u, 128u, 256u, 512u, 2048u })
  {
    const auto path = directory.path() / (std::to_string(size) + ".tga");
    writeFile(path, makeTga(size, size, 1));

    const vke::TextureSource source { .path = path.string(), .cache = cache };
    const double made = bestOf(5, [&] {
      static_cast<void>(vke::loadMipChain({ .path = source.path }, 8192, MipEncoding::linear));
    });
    static_cast<void>(vke::loadMipChain(source, 8192, MipEncoding::linear));
    static_cast<void>(waitForCache(*cache));

    std::cout << size << " x " << size << " TGA: made in " << made << " ms, read in " << bestOf(5, [&] {
      static_cast<void>(vke::loadMipChain(source, 8192, MipEncoding::linear));
    }) << " ms, its floor in " << bestOf(5, [&] {
      static_cast<void>(vke::loadMipChain(source, 8192, MipEncoding::linear, { .needed = { .levels = 0 } }));
    }) << " ms\n";
  }

  cache->cancel();
}
