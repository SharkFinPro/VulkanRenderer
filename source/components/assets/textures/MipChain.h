#ifndef VKE_MIPCHAIN_H
#define VKE_MIPCHAIN_H

#include "ImageFile.h"
#include <algorithm>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace vke {

  // The mip levels of a 2D texture and which of them the GPU keeps, on the CPU. Engine independent: checked by the
  // mipChain headless test.

  inline constexpr uint32_t s_mipTexelBytes = 4;

  // The largest side of the finest level a texture never goes without
  inline constexpr uint32_t s_mipFloorExtent = 64;

  // How a texture's color channels are stored, which decides the space they are averaged in. Alpha is always linear.
  enum class MipEncoding : uint8_t { linear, srgb };

  // Vulkan's: halved per level, rounded down, at least 1
  [[nodiscard]] constexpr uint32_t mipExtent(const uint32_t extent,
                                             const uint32_t level)
  {
    return std::max(level < 32 ? extent >> level : 0u, 1u);
  }

  [[nodiscard]] constexpr uint32_t mipLevelCount(const uint32_t width,
                                                 const uint32_t height)
  {
    return static_cast<uint32_t>(std::bit_width(std::max({ width, height, 1u })));
  }

  // How many levels, counted from the coarsest, are always kept: those of at most s_mipFloorExtent a side, or the whole
  // chain of a smaller texture
  [[nodiscard]] constexpr uint32_t mipFloorCount(const uint32_t width,
                                                 const uint32_t height)
  {
    return std::min(mipLevelCount(width, height), mipLevelCount(s_mipFloorExtent, s_mipFloorExtent));
  }

  // The bytes of the coarsest levelCount levels of a width x height texture's chain
  [[nodiscard]] constexpr uint64_t mipTailBytes(const uint32_t width,
                                                const uint32_t height,
                                                const uint32_t levelCount)
  {
    const uint32_t levels = mipLevelCount(width, height);
    uint64_t bytes = 0;

    for (uint32_t level = levels - std::min(levelCount, levels); level < levels; ++level)
    {
      bytes += static_cast<uint64_t>(mipExtent(width, level)) * mipExtent(height, level) * s_mipTexelBytes;
    }

    return bytes;
  }

  // Writes the level below a width x height RGBA8 one: every texel is the average of the area it covers, also where an odd
  // size makes that two and a half texels. With weighColorByAlpha a texel's color counts by its alpha, so what a
  // transparent texel hides does not show at the edges of a cutout, except where all of them are transparent.
  void downsampleMip(const unsigned char* source,
                     uint32_t width,
                     uint32_t height,
                     MipEncoding encoding,
                     bool weighColorByAlpha,
                     unsigned char* destination);

  // An image and the levels under it down to 1x1, tightly packed RGBA8. Move-only.
  class MipChain {
  public:
    MipChain() = default;

    // Colors are weighed by alpha unless the image has the same alpha everywhere
    MipChain(ImageFile image,
             MipEncoding encoding);

    [[nodiscard]] bool empty() const;

    [[nodiscard]] uint32_t getWidth() const;

    [[nodiscard]] uint32_t getHeight() const;

    [[nodiscard]] uint32_t getLevelCount() const;

    [[nodiscard]] const unsigned char* getLevel(uint32_t level) const;

  private:
    // Level 0, as decoded
    ImageFile m_image;

    // The others, one after another from level 1 on
    std::unique_ptr<unsigned char[]> m_coarser;

    // Where each of them starts in m_coarser
    std::vector<size_t> m_offsets;
  };

  // Where a texture's levels come from when the GPU needs them again after they were dropped.
  struct TextureSource {
    // The file it was loaded from, which is decoded again
    std::string path;
  };

  // Reads the source and makes its levels; the one place textures get them from. May run on any thread. Throws as
  // loadImageFile does.
  [[nodiscard]] MipChain loadMipChain(const TextureSource& source,
                                      uint32_t maxDimension,
                                      MipEncoding encoding);

} // namespace vke

#endif //VKE_MIPCHAIN_H
