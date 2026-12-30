#ifndef VKE_BLOCKCOMPRESSION_H
#define VKE_BLOCKCOMPRESSION_H

#include "MipChain.h"
#include "MipFormat.h"
#include <cstdint>

namespace vke {

  // Engine independent: checked by the blockCompression headless test

  // Of what the encoder makes: another for every change that gives other blocks, a new stb_dxt included, since the
  // blocks made before are kept in the derived data cache (MipCache.h)
  inline constexpr uint32_t s_blockCompressionVersion = 1;

  enum class BlockQuality : uint8_t {
    normal,
    // Fits the colors of each block twice
    high
  };

  // Encodes rows of blocks, counted in blocks, of a width x height RGBA8 level into the level that starts at
  // destination. Blocks over the edge repeat the last texels. format is not rgba8.
  void compressRows(const unsigned char* texels,
                    uint32_t width,
                    uint32_t height,
                    MipFormat format,
                    BlockQuality quality,
                    MipRowRange blockRows,
                    unsigned char* destination);

  // The coarsest levelCount levels of an uncompressed chain that has them, each encoded from its own texels. Shares the
  // work with the work's pool, if there is one. Empty when cancelled.
  [[nodiscard]] MipChain compressMips(const MipChain& chain,
                                      MipFormat format,
                                      uint32_t levelCount,
                                      const MipWork& work = {});

} // namespace vke

#endif //VKE_BLOCKCOMPRESSION_H
