#ifndef VKE_MIPFORMAT_H
#define VKE_MIPFORMAT_H

#include "TextureCompression.h"
#include "utilities/TexelBlock.h"
#include <cstdint>

namespace vke {

  // How the texels of a texture's mip levels are stored. Engine independent: checked by the blockCompression headless
  // test.
  enum class MipFormat : uint8_t {
    rgba8,
    // 4 x 4 texels in 8 bytes, without alpha
    bc1,
    // The same with 8 more bytes of alpha
    bc3
  };

  // Chains that take less than this uncompressed stay so, and are not kept in the derived data cache: they are not worth
  // finding or making smaller
  inline constexpr uint64_t s_smallMipBytes = 64 * 1024;

  [[nodiscard]] constexpr TexelBlock texelBlock(const MipFormat format)
  {
    switch (format)
    {
      case MipFormat::bc1:
        return { .bytes = 8, .extent = 4 };
      case MipFormat::bc3:
        return { .bytes = 16, .extent = 4 };
      default:
        return { .bytes = 4, .extent = 1 };
    }
  }

  // How many times as much a level takes uncompressed
  [[nodiscard]] constexpr uint8_t uncompressedTimes(const MipFormat format)
  {
    const TexelBlock block = texelBlock(format);

    return static_cast<uint8_t>(block.extent * block.extent * texelBlock(MipFormat::rgba8).bytes / block.bytes);
  }

  // What a texture is stored in once it is as it should be, given what its whole chain takes uncompressed and whether
  // every texel of it is opaque. Any other alpha takes BC3: the one bit BC1 has for it would turn the soft edges that
  // cutouts have in their coarser levels hard.
  [[nodiscard]] constexpr MipFormat chooseMipFormat(const TextureCompression compression,
                                                    const uint64_t uncompressedBytes,
                                                    const bool opaque)
  {
    if (compression == TextureCompression::none || uncompressedBytes < s_smallMipBytes)
    {
      return MipFormat::rgba8;
    }

    return opaque ? MipFormat::bc1 : MipFormat::bc3;
  }

} // namespace vke

#endif //VKE_MIPFORMAT_H
