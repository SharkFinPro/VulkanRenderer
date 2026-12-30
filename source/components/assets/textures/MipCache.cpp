#include "MipCache.h"
#include "components/assets/cache/DerivedDataCache.h"
#include "utilities/Hash64.h"
#include <algorithm>
#include <cstddef>
#include <exception>
#include <filesystem>
#include <memory>
#include <span>
#include <system_error>
#include <utility>

namespace vke {

  namespace {

    // Whether the entry is a chain of the texels the engine uses, no larger than allowed
    [[nodiscard]] bool isMipChain(const CacheFileReader& reader,
                                  const uint32_t maxDimension)
    {
      const auto [width, height, levels, format] = reader.getInfo();

      // The size first: the bytes of a level do not overflow then
      if (width == 0 || height == 0 || width > maxDimension || height > maxDimension ||
          format != static_cast<uint32_t>(CachedPixelFormat::rgba8) || levels != mipLevelCount(width, height) ||
          levels != reader.getSectionCount())
      {
        return false;
      }

      for (uint32_t level = 0; level < levels; ++level)
      {
        if (reader.getSectionBytes(levels - 1 - level) != mipLevelBytes(width, height, level))
        {
          return false;
        }
      }

      return true;
    }

  } // namespace

  std::optional<CacheKey> mipCacheKey(const std::string& path,
                                      const MipEncoding encoding)
  {
    try
    {
      const std::filesystem::path absolute = std::filesystem::absolute(path).lexically_normal();
      // Asks the system once for both where that is possible
      const std::filesystem::directory_entry file(absolute);
      const uint64_t bytes = file.file_size();
      const auto modified = static_cast<uint64_t>(file.last_write_time().time_since_epoch().count());

      const auto& native = absolute.native();

      return CacheKey {
        .kind = CacheKind::mipChain,
        .name = Hash64()
          .update(static_cast<uint64_t>(CacheKind::mipChain))
          .update(static_cast<uint64_t>(encoding))
          .update(native.data(), native.size() * sizeof(native[0]))
          .digest(),
        .stamp = Hash64().update(bytes).update(modified).update(s_mipChainVersion).digest()
      };
    }
    catch (const std::exception&)
    {
      // Decoding it says what is wrong
      return std::nullopt;
    }
  }

  MipChain readCachedMips(DerivedDataCache& cache,
                          const CacheKey& key,
                          const uint32_t maxDimension,
                          const MipsNeeded& needed)
  {
    std::optional<CacheFileReader> reader = cache.find(key);

    if (!reader || !isMipChain(*reader, maxDimension))
    {
      return {};
    }

    const auto [width, height, levels, format] = reader->getInfo();
    const uint32_t count = std::clamp(needed.levels, mipFloorCount(width, height), levels);
    const uint32_t resident = std::min(needed.resident, count - 1);
    const uint64_t bytes = mipTailBytes(width, height, count) - mipTailBytes(width, height, resident);

    StoredMips stored {
      .width = width,
      .height = height,
      .finestLevel = levels - count,
      .levelCount = count - resident,
      // Not value initialized, as reading writes every byte
      .texels = std::unique_ptr<unsigned char[]>(new unsigned char[static_cast<size_t>(bytes)])
    };

    if (!reader->readSections(resident, stored.levelCount, stored.texels.get()))
    {
      return {};
    }

    cache.countHit(key, reader->getBytesRead());

    return MipChain(std::move(stored));
  }

  void cacheMips(DerivedDataCache& cache,
                 const CacheKey& key,
                 const MipChain& chain)
  {
    if (chain.byteCount() < s_minCachedMipBytes)
    {
      return;
    }

    CacheEntry entry {
      .key = key,
      .info = { chain.getWidth(), chain.getHeight(), chain.getLevelCount(),
                static_cast<uint32_t>(CachedPixelFormat::rgba8) },
      .sections = {},
      .owner = chain.getOwner()
    };

    for (uint32_t level = chain.getLevelCount(); level-- > 0;)
    {
      entry.sections.emplace_back(chain.getLevel(level),
                                  static_cast<size_t>(mipLevelBytes(chain.getWidth(), chain.getHeight(), level)));
    }

    cache.write(std::move(entry));
  }

} // namespace vke
