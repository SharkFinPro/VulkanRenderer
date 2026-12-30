#ifndef VKE_MIPCHAIN_H
#define VKE_MIPCHAIN_H

#include "ImageFile.h"
#include "utilities/JobPool.h"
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
    const uint32_t levels = mipLevelCount(width, height);
    uint32_t finest = 0;

    while (mipExtent(std::max(width, height), finest) > s_mipFloorExtent)
    {
      ++finest;
    }

    return levels - finest;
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

  // Rows of a level
  struct MipRowRange {
    uint32_t first = 0;
    uint32_t count = 0;
  };

  // Writes rows of the level below a width x height RGBA8 one, which starts at destination: every texel is the average of
  // the area it covers, also where an odd size makes that two and a half texels. With weighColorByAlpha a texel's color
  // counts by its alpha, so what a transparent texel hides does not show at the edges of a cutout, except where all of
  // them are transparent.
  void downsampleMip(const unsigned char* source,
                     uint32_t width,
                     uint32_t height,
                     MipEncoding encoding,
                     bool weighColorByAlpha,
                     MipRowRange rows,
                     unsigned char* destination);

  // How the levels of a chain are made
  struct MipWork {
    // Shares the work with the calling thread. Null: that does it alone, as on a worker, which has others beside it.
    JobPool* pool = nullptr;
    // Looked at before decoding and before each level. A decode that has begun runs to its end.
    const CancellationToken* cancellation = nullptr;

    [[nodiscard]] bool isCancelled() const
    {
      return cancellation != nullptr && cancellation->isCancelled();
    }
  };

  // An image and the levels under it down to 1x1, tightly packed RGBA8. Move-only.
  class MipChain {
  public:
    MipChain() = default;

    // Colors are weighed by alpha unless the image has the same alpha everywhere. Empty when cancelled.
    MipChain(ImageFile image,
             MipEncoding encoding,
             const MipWork& work = {});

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

    void makeLevel(uint32_t level,
                   MipEncoding encoding,
                   bool weighColorByAlpha,
                   JobPool* pool);
  };

  // Where a texture's levels come from when the GPU needs them again after they were dropped.
  struct TextureSource {
    // The file it was loaded from, which is decoded again
    std::string path;
    // The size it must have, or 0 before it was read for the first time
    uint32_t width = 0;
    uint32_t height = 0;
  };

  // Reads the source and makes its levels; the one place textures get them from. May run on any thread. Throws as
  // loadImageFile does, and std::runtime_error when the size is not the source's. Empty when cancelled.
  [[nodiscard]] MipChain loadMipChain(const TextureSource& source,
                                      uint32_t maxDimension,
                                      MipEncoding encoding,
                                      const MipWork& work = {});

} // namespace vke

#endif //VKE_MIPCHAIN_H
