#ifndef VKE_MIPCACHE_H
#define VKE_MIPCACHE_H

#include "MipChain.h"
#include "components/assets/cache/CacheFile.h"
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>

namespace vke {

  // The mip levels of image files in the derived data cache, for loadMipChain. An entry's info is the width, the
  // height, the number of levels and the CachedPixelFormat, and its sections are the levels, the coarsest first, so
  // that those a texture gains or starts with are next to each other. Engine independent: checked by the
  // derivedDataCache headless test.

  // How the texels of an entry are stored
  enum class CachedPixelFormat : uint32_t {
    rgba8 = 0
  };

  // Chains smaller than this are not stored: making one takes about as long as finding it
  inline constexpr uint64_t s_minCachedMipBytes = 64 * 1024;

  // Bytes of a file that its stamp samples, at its start, middle and end each
  inline constexpr size_t s_mipSampleBytes = 4096;

  // Names the file by where the system finds it, so that every spelling of its path has one entry and none has another
  // file's, and dates it by its size, its modification time and samples of its bytes. A change between the samples that
  // keeps the size and the time is not noticed. Nothing when the file is not there or cannot be read.
  [[nodiscard]] std::optional<CacheKey> mipCacheKey(const std::string& path,
                                                    MipEncoding encoding);

  // Only what is needed, read in one go. Empty when the source's cache, which must not be null, does not have it, or
  // has it larger than maxDimension or in another size than the source must have.
  [[nodiscard]] MipChain readCachedMips(const TextureSource& source,
                                        const CacheKey& key,
                                        uint32_t maxDimension,
                                        const MipsNeeded& needed);

  // Stores what was made of the source's file, whose key was the given one before it was read. Not when it is another
  // by now: whether the levels are of what the file was or is, or of a part of each, cannot be told then. Shares the
  // texels with the cache until they are written. The chain must be whole.
  void cacheMips(const TextureSource& source,
                 const CacheKey& key,
                 MipEncoding encoding,
                 const MipChain& chain);

} // namespace vke

#endif //VKE_MIPCACHE_H
