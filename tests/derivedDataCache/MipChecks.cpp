// The mip levels of textures in the cache (MipCache.h): what is read is what would be made, and nothing else is ever
// used
#include "Checks.h"
#include "source/components/assets/textures/MipCache.h"
#include "source/components/assets/textures/MipChain.h"
#include "source/utilities/JobPool.h"
#include <algorithm>
#include <chrono>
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
#include <system_error>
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
    std::mt19937 numbers(seed);

    for (size_t i = 0; i < static_cast<size_t>(width) * height * 4; ++i)
    {
      bytes.push_back(static_cast<unsigned char>(numbers()));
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
      for (const MipEncoding encoding : { MipEncoding::linear, MipEncoding::srgb, MipEncoding::data })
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

  // What an entry of a chain says of itself, with sections of the sizes these levels have
  struct ForgedMips {
    vke::CacheInfo info;
    std::vector<Bytes> sections;

    ForgedMips(const uint32_t width,
               const uint32_t height,
               const vke::MipFormat format = vke::MipFormat::rgba8)
      : info { width, height, vke::mipLevelCount(width, height),
               static_cast<uint32_t>(format == vke::MipFormat::rgba8 ? vke::CachedPixelFormat::rgba8
                                                                     : vke::CachedPixelFormat::bc3) }
    {
      for (uint32_t level = info[2]; level-- > 0;)
      {
        sections.emplace_back(static_cast<size_t>(vke::mipLevelBytes(width, height, level, format)));
      }
    }

    // Takes the place of the key's entry, with a header that says all is well
    [[nodiscard]] bool store(const DerivedDataCache& cache,
                             const CacheKey& key) const
    {
      vke::CacheEntry entry { .key = key, .info = info, .sections = {}, .owner = {} };

      for (const Bytes& section : sections)
      {
        entry.sections.emplace_back(section);
      }

      return vke::writeCacheFile(cache.pathOf(key), entry, {}) == vke::CacheWriteResult::written;
    }
  };

  // Whether a texture of 256 x 200 texels takes a forged entry
  struct ForgedReader {
    vke::TextureSource source;
    CacheKey key;

    [[nodiscard]] bool accepts(const ForgedMips& forged,
                               const uint32_t maxDimension = 4096) const
    {
      check(forged.store(*source.cache, key), "the entry is written");

      return !vke::readCachedMips(source, key, maxDimension, {}).empty();
    }

    // One that is right but for the change
    template <typename F>
    [[nodiscard]] bool acceptsChange(F&& change) const
    {
      ForgedMips forged(256, 200);
      change(forged);

      return accepts(forged);
    }
  };

  // Whole entries of the file's key that are no chain a texture could have. Each differs in one thing from one that is,
  // so that no other check refuses it.
  void checkHostileMips(const TestDirectory& directory,
                        vke::JobPool& pool)
  {
    const auto path = directory.path() / "hostile.tga";
    writeFile(path, makeTga(256, 200, 2));

    const ForgedReader reader {
      .source = { .path = path.string(), .cache = openCache(directory.cachePath() / "hostileCache", pool) },
      .key = *vke::mipCacheKey(path.string(), MipEncoding::linear)
    };

    check(reader.acceptsChange([](auto&) {}), "the entry is fine before it is changed");
    check(reader.accepts({ 256, 200 }, 256) && !reader.accepts({ 256, 200 }, 255) && !reader.accepts({ 200, 256 }, 255),
          "one larger than the device allows is not used");
    check(!reader.acceptsChange([](auto& forged) { forged.info[3] = 1; }), "nor one of another pixel format");
    check(!reader.acceptsChange([](auto& forged) { forged.info[2] = 0xFFFFFFFF; }) &&
          !reader.acceptsChange([](auto& forged) {
            --forged.info[2];
            forged.sections.erase(forged.sections.begin());
          }) &&
          !reader.acceptsChange([](auto& forged) {
            ++forged.info[2];
            forged.sections.insert(forged.sections.begin(), Bytes(4));
          }), "nor another number of levels, even with a section for each");
    check(!reader.acceptsChange([](auto& forged) { forged.sections.pop_back(); }) &&
          !reader.acceptsChange([](auto& forged) { forged.sections.emplace_back(4); }), "nor another number of sections");
    check(!reader.acceptsChange([](auto& forged) { forged.info[0] = 255; }) &&
          !reader.acceptsChange([](auto& forged) { forged.info[1] = 201; }), "nor another size than its levels have");
    check(!reader.accepts({ 0, 200 }) && !reader.accepts({ 256, 0 }), "nor one without texels");

    int accepted = 0;

    for (size_t section = 0; section < ForgedMips(256, 200).sections.size(); ++section)
    {
      accepted += reader.acceptsChange([section](auto& forged) { forged.sections[section].push_back(0); });
      accepted += reader.acceptsChange([section](auto& forged) { forged.sections[section].pop_back(); });
    }

    check(accepted == 0, "nor one with a level that is longer or shorter");
    reader.source.cache->cancel();
  }

  // A chain that is one, but not of the size the texture has: it must be made again, not fail a file that is fine
  void checkOtherSize(const TestDirectory& directory,
                      vke::JobPool& pool)
  {
    const auto path = directory.path() / "otherSize.tga";
    writeFile(path, makeTga(256, 200, 2));

    const vke::TextureSource source { .path = path.string(), .width = 256, .height = 200,
                                      .cache = openCache(directory.cachePath() / "otherSizeCache", pool) };
    const std::optional<CacheKey> key = vke::mipCacheKey(source.path, MipEncoding::linear);
    const MipChain whole = vke::loadMipChain({ .path = source.path }, 4096, MipEncoding::linear);
    bool same = true;
    bool replaced = true;

    for (const auto& [width, height] : { std::pair { 128u, 200u }, std::pair { 256u, 100u } })
    {
      check(ForgedMips(width, height).store(*source.cache, *key), "the entry is written");

      MipChain chain;
      const bool failed = throws([&] { chain = vke::loadMipChain(source, 4096, MipEncoding::linear); });
      same = same && !failed && matches(chain, whole, 0, whole.getLevelCount());
      check(waitForCache(*source.cache), "the cache comes to rest");
      replaced = replaced && matches(vke::readCachedMips(source, *key, 4096, {}), whole, 0, whole.getLevelCount());
    }

    check(same, "an entry of another size than the texture's is not used");
    check(replaced, "and is replaced");
    source.cache->cancel();
  }

  void checkPaths(const TestDirectory& directory,
                  vke::JobPool& pool)
  {
    const auto images = directory.path() / "paths";
    std::filesystem::create_directories(images / "sub");
    writeFile(images / "a.tga", makeTga(200, 200, 6));

    const auto cache = openCache(directory.cachePath() / "pathsCache", pool);
    static_cast<void>(Loader { cache, (images / "a.tga").string() }.load());
    check(Loader { cache, (images / "sub" / ".." / "." / "a.tga").string() }.hits(),
          "another spelling of a path finds the same entry");

    // A directory link/.. that is not the one the link is in, with a file of the same name, size and time
    std::filesystem::create_directories(images / "other" / "target");
    writeFile(images / "other" / "a.tga", makeTga(200, 200, 7));
    std::filesystem::last_write_time(images / "other" / "a.tga", std::filesystem::last_write_time(images / "a.tga"));

    std::error_code error;
    std::filesystem::create_directory_symlink(images / "other" / "target", images / "link", error);

    if (!error)
    {
      const std::string through = (images / "link" / ".." / "a.tga").string();
      const MipChain direct = vke::loadMipChain({ .path = (images / "a.tga").string() }, 4096, MipEncoding::linear);
      const MipChain linked = vke::loadMipChain({ .path = through }, 4096, MipEncoding::linear);
      const auto fresh = openCache(directory.cachePath() / "linkCache", pool);

      // What a link's .. is differs between systems. What is read must be what the system opens under each path.
      check(matches(Loader { fresh, through }.load(), linked, 0, linked.getLevelCount()) &&
            matches(Loader { fresh, (images / "a.tga").string() }.load(), direct, 0, direct.getLevelCount()) &&
            matches(Loader { fresh, through }.load(), linked, 0, linked.getLevelCount()),
            "a path through a link never has the entry of another file");
      fresh->cancel();
    }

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
    check(matches(loader.load(), changed, 0, changed.getLevelCount()),
          "one written again is not taken for the old one");
    check(loader.hits(), "and found from then on");

    std::filesystem::last_write_time(path, time + std::chrono::seconds(2));
    const bool touchedFoundAtOnce = loader.hits();
    const bool touchedFoundAgain = loader.hits();
    check(!touchedFoundAtOnce, "one that was only touched is read once more");
    check(touchedFoundAgain, "and is stored again under its new time");

    writeFile(path, makeTga(200, 200, 5));
    std::filesystem::last_write_time(path, time + std::chrono::seconds(2));
    const bool replacedFoundAtOnce = loader.hits();
    const bool replacedFoundAgain = loader.hits();
    check(!replacedFoundAtOnce, "one replaced with its size and time kept is noticed by its samples");
    check(replacedFoundAgain, "and is stored again under its new samples");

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

  // Which bytes of a file its stamp covers when its size and time stay
  void checkSamples(const TestDirectory& directory)
  {
    const auto path = directory.path() / "samples.tga";
    const Bytes original = makeTga(200, 200, 8);
    writeFile(path, original);
    const auto time = std::filesystem::last_write_time(path);
    const std::optional<CacheKey> key = vke::mipCacheKey(path.string(), MipEncoding::linear);

    const auto notices = [&](const size_t at) {
      Bytes changed = original;
      changed[at] ^= 1;
      writeFile(path, changed);
      std::filesystem::last_write_time(path, time);

      return vke::mipCacheKey(path.string(), MipEncoding::linear) != key;
    };

    const size_t half = vke::s_mipSampleBytes / 2;
    const size_t middle = original.size() / 2;
    const size_t end = original.size();

    check(notices(0) && notices(2 * half - 1), "a change at the start of a file is noticed");
    check(notices(middle - half + 1) && notices(middle + half - 1), "in its middle");
    check(notices(end - 2 * half) && notices(end - 1), "and at its end");
    // The documented limit of not reading all of the file
    check(!notices(4 * half) && !notices(end - 4 * half), "but not one in between");

    writeFile(path, {});
    check(vke::mipCacheKey(path.string(), MipEncoding::linear).has_value(), "an empty file has a key too");
    check(vke::mipCacheKey(path.string(), MipEncoding::linear)->name
          != vke::mipCacheKey(path.string(), MipEncoding::data)->name, "colors and data have their own entries");
    check(!vke::mipCacheKey(directory.path().string(), MipEncoding::linear), "but not a directory");
  }

  // One whose samples are next to each other or overlap
  void checkSmallSamples(const TestDirectory& directory)
  {
    const auto path = directory.path() / "smallSamples.tga";
    writeFile(path, {});
    const auto time = std::filesystem::last_write_time(path);
    bool all = true;

    const auto keyOf = [&](const Bytes& bytes) {
      writeFile(path, bytes);
      std::filesystem::last_write_time(path, time);

      return vke::mipCacheKey(path.string(), MipEncoding::linear);
    };

    for (const size_t size : { size_t { 1 }, vke::s_mipSampleBytes, 3 * vke::s_mipSampleBytes })
    {
      Bytes bytes(size);
      const std::optional<CacheKey> before = keyOf(bytes);

      for (size_t at = 0; at < size; at += 511)
      {
        bytes[at] = 1;
        all = all && before && keyOf(bytes) != before;
        bytes[at] = 0;
      }
    }

    check(all, "a small file is covered whole");
  }

  // The file is another one by the time its levels are made
  void checkChangeWhileDecoding(const TestDirectory& directory,
                                vke::JobPool& pool)
  {
    const auto path = directory.path() / "decoding.tga";
    writeFile(path, makeTga(200, 200, 9));

    const vke::TextureSource source { .path = path.string(),
                                      .cache = openCache(directory.cachePath() / "decodingCache", pool) };
    const std::optional<CacheKey> before = vke::mipCacheKey(source.path, MipEncoding::linear);
    const MipChain chain = vke::loadMipChain({ .path = source.path }, 4096, MipEncoding::linear);

    writeFile(path, makeTga(200, 200, 10));
    vke::cacheMips(source, *before, MipEncoding::linear, chain);
    check(waitForCache(*source.cache) && !source.cache->find(*before) &&
          source.cache->getStatistics().entriesDropped == 1, "levels of a file that changed meanwhile are not stored");
    source.cache->cancel();
  }

  // As a palette reads a compressed texture, of whose file the cache has uncompressed levels already or not
  void checkNotStored(const std::filesystem::path& path,
                      const std::shared_ptr<vke::DerivedDataCache>& cache)
  {
    const auto other = path.parent_path() / "notStored.tga";
    writeFile(other, makeTga(300, 200, 12));

    const auto before = cache->getStatistics();
    const MipChain found = vke::loadMipChain({ .path = path.string(), .cache = cache }, 4096, MipEncoding::linear,
                                             { .stores = false });
    const MipChain made = vke::loadMipChain({ .path = other.string(), .cache = cache }, 4096, MipEncoding::linear,
                                            { .stores = false });

    check(waitForCache(*cache), "the cache comes to rest again");
    check(cache->getStatistics().hits == before.hits + 1 && !found.empty(), "levels not to be stored are found");
    check(cache->getStatistics().entriesWritten == before.entriesWritten && made.getFinestLevel() == 0,
          "or made, and the cache is left as it was");
  }

  // Entries of compressed and uncompressed levels of one file, each found by what asks for it
  void checkCompressed(const TestDirectory& directory,
                       vke::JobPool& pool)
  {
    const auto path = directory.path() / "compressed.tga";
    writeFile(path, makeTga(300, 200, 11));

    constexpr auto fast = vke::TextureCompression::fast;
    const auto cache = openCache(directory.cachePath() / "compressedCache", pool);
    const auto load = [&](const vke::TextureCompression compression,
                          const vke::MipWork& work = {}) {
      MipChain chain = vke::loadMipChain({ .path = path.string(), .cache = cache, .compression = compression }, 4096,
                                         MipEncoding::linear, work);
      check(waitForCache(*cache), "the cache comes to rest");

      return chain;
    };

    const MipChain uncompressed = load(vke::TextureCompression::none);
    const MipChain interim = load(fast, { .interim = true });
    check(interim.getFormat() == vke::MipFormat::rgba8 && cache->getStatistics().entriesWritten == 1,
          "uncompressed levels are not stored for a texture that is to be compressed");

    // Needing few, it still makes all for the cache
    const MipChain made = load(fast, { .needed = { .levels = 7 } });
    const uint64_t hits = cache->getStatistics().hits;
    const MipChain found = load(fast, { .interim = true });
    check(made.getFormat() == vke::MipFormat::bc3 && hits == 0, "levels of another form are not taken for them");
    check(cache->getStatistics().hits == 1 && found.getFinestLevel() == 0 && found.byteCount() == made.byteCount() &&
          std::memcmp(found.getLevel(8), made.getLevel(8), static_cast<size_t>(made.byteCount())) == 0,
          "compressed ones are found as they were made, also where uncompressed ones would do");
    check(load(fast, { .needed = { .levels = 7, .resident = 6 } }).byteCount() ==
          vke::mipLevelBytes(300, 200, 2, vke::MipFormat::bc3), "and read as far as needed");
    check(matches(load(vke::TextureCompression::none), uncompressed, 0, uncompressed.getLevelCount()) &&
          cache->getStatistics().entriesWritten == 2, "without taking the place of the others");
    checkNotStored(path, cache);
    cache->cancel();
  }

  void checkHostileCompressed(const TestDirectory& directory,
                              vke::JobPool& pool)
  {
    const auto path = directory.path() / "hostileBlocks.tga";
    writeFile(path, makeTga(256, 200, 2));

    ForgedReader reader {
      .source = { .path = path.string(), .cache = openCache(directory.cachePath() / "hostileBlocksCache", pool),
                  .compression = vke::TextureCompression::fast },
      .key = *vke::mipCacheKey(path.string(), MipEncoding::linear, vke::TextureCompression::fast)
    };
    const ForgedMips blocks(256, 200, vke::MipFormat::bc3);

    check(reader.key.name != vke::mipCacheKey(path.string(), MipEncoding::linear)->name, "each form has its own entry");
    check(reader.accepts(blocks), "one of blocks is used");
    check(!reader.accepts(ForgedMips(256, 200)), "but not one of texels");

    ForgedMips wrong = blocks;
    wrong.info[3] = static_cast<uint32_t>(vke::CachedPixelFormat::bc1);
    check(!reader.accepts(wrong), "nor one that says it has other blocks than it has");
    wrong.info[3] = 3;
    check(!reader.accepts(wrong), "or blocks nobody knows");

    reader.source.width = 256;
    reader.source.height = 200;
    reader.source.format = vke::MipFormat::bc1;
    check(!reader.accepts(blocks), "nor one of another format than the texture has");
    reader.source.cache->cancel();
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
  checkOtherSize(directory, pool);
  checkPaths(directory, pool);
  checkChangedSource(directory, pool);
  checkSamples(directory);
  checkSmallSamples(directory);
  checkChangeWhileDecoding(directory, pool);
  checkCompressed(directory, pool);
  checkHostileCompressed(directory, pool);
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
