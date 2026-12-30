#ifndef VKE_MIPCACHE_H
#define VKE_MIPCACHE_H

#include "MipChain.h"
#include "components/assets/cache/CacheFile.h"
#include <cstdint>
#include <optional>
#include <string>

namespace vke {

  // The mip levels of image files in the derived data cache, for loadMipChain. An entry's info is the width, the height,
  // the number of levels and the CachedPixelFormat, and its sections are the levels, the coarsest first, so that those a
  // texture gains or starts with are next to each other. Engine independent: checked by the derivedDataCache headless test.

  // How the texels of an entry are stored
  enum class CachedPixelFormat : uint32_t {
    rgba8 = 0
  };

  // Chains smaller than this are not stored: making one takes about as long as finding it
  inline constexpr uint64_t s_minCachedMipBytes = 64 * 1024;

  // Names the file by its absolute path and dates it by its size and modification time, without reading it: a file
  // replaced by one with the same of both is not noticed. Nothing when the file is not there.
  [[nodiscard]] std::optional<CacheKey> mipCacheKey(const std::string& path,
                                                    MipEncoding encoding);

  // Only what is needed, read in one go. Empty when the cache does not have it, or has it larger than maxDimension.
  [[nodiscard]] MipChain readCachedMips(DerivedDataCache& cache,
                                        const CacheKey& key,
                                        uint32_t maxDimension,
                                        const MipsNeeded& needed);

  // Shares the texels with the cache until they are written. The chain must be whole.
  void cacheMips(DerivedDataCache& cache,
                 const CacheKey& key,
                 const MipChain& chain);

} // namespace vke

#endif //VKE_MIPCACHE_H
