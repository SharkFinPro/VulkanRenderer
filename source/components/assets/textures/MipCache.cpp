#include "MipCache.h"
#include "components/assets/cache/DerivedDataCache.h"
#include "components/assets/cache/RegularFile.h"
#include "utilities/Hash64.h"
#include <algorithm>
#include <array>
#include <cstddef>
#include <exception>
#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <string>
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

    // Whether a texture that must have the source's size can use the entry
    [[nodiscard]] bool hasSize(const CacheFileReader& reader,
                               const TextureSource& source)
    {
      return source.width == 0 || (reader.getInfo()[0] == source.width && reader.getInfo()[1] == source.height);
    }

    // Of the samples, which cover all of a small file. An uncompressed image has the same size whatever it shows, and
    // installers and copies may give files a fixed time, so these alone tell little.
    [[nodiscard]] std::optional<uint64_t> hashSamples(const std::filesystem::path& path)
    {
      std::optional<RegularFile> file = RegularFile::find(path);

      if (!file)
      {
        return std::nullopt;
      }

      std::array<unsigned char, s_mipSampleBytes> sample {};
      const uint64_t bytes = std::min<uint64_t>(file->getSize(), sample.size());
      const uint64_t last = file->getSize() - bytes;
      Hash64 hash;

      for (const uint64_t offset : { uint64_t { 0 }, last / 2, last })
      {
        const std::span<unsigned char> read = std::span(sample).first(static_cast<size_t>(bytes));

        if (!file->readAt(offset, read))
        {
          return std::nullopt;
        }

        hash.update(read.data(), read.size());
      }

      return hash.digest();
    }

    // Not made normal by its text: what follows a link in it is not beside the link
    [[nodiscard]] std::filesystem::path resolve(const std::filesystem::path& path)
    {
      std::error_code error;
      std::filesystem::path resolved = std::filesystem::weakly_canonical(path, error);

      return error ? std::filesystem::absolute(path) : resolved;
    }

  } // namespace

  std::optional<CacheKey> mipCacheKey(const std::string& path,
                                      const MipEncoding encoding)
  {
    try
    {
      // As the decoder opens it. Asks the system once for both where that is possible.
      const std::filesystem::directory_entry file { std::filesystem::path(path) };
      const uint64_t bytes = file.file_size();
      const auto modified = static_cast<uint64_t>(file.last_write_time().time_since_epoch().count());
      const std::optional<uint64_t> samples = hashSamples(file.path());

      if (!samples)
      {
        return std::nullopt;
      }

      const std::filesystem::path resolved = resolve(file.path());
      const auto& native = resolved.native();

      return CacheKey {
        .kind = CacheKind::mipChain,
        .name = Hash64()
          .update(static_cast<uint64_t>(CacheKind::mipChain))
          .update(static_cast<uint64_t>(encoding))
          .update(native.data(), native.size() * sizeof(native[0]))
          .digest(),
        .stamp = Hash64().update(bytes).update(modified).update(*samples).update(s_mipChainVersion).digest()
      };
    }
    catch (const std::exception&)
    {
      // Decoding it says what is wrong
      return std::nullopt;
    }
  }

  MipChain readCachedMips(const TextureSource& source,
                          const CacheKey& key,
                          const uint32_t maxDimension,
                          const MipsNeeded& needed)
  {
    try
    {
      std::optional<CacheFileReader> reader = source.cache->find(key);

      if (!reader || !isMipChain(*reader, maxDimension) || !hasSize(*reader, source))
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

      const uint64_t bytesRead = reader->getBytesRead();
      MipChain chain(std::move(stored));

      source.cache->countHit(key, bytesRead);

      return chain;
    }
    catch (const std::exception&)
    {
      // No memory for them, which decoding the file may find or say it lacks
      return {};
    }
  }

  void cacheMips(const TextureSource& source,
                 const CacheKey& key,
                 const MipEncoding encoding,
                 const MipChain& chain)
  {
    if (chain.byteCount() < s_minCachedMipBytes)
    {
      return;
    }

    if (mipCacheKey(source.path, encoding) != key)
    {
      source.cache->countNotStored();
      return;
    }

    try
    {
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

      source.cache->write(std::move(entry));
    }
    catch (const std::exception&)
    {
      // No memory for the list of its levels
      source.cache->countNotStored();
    }
  }

} // namespace vke
