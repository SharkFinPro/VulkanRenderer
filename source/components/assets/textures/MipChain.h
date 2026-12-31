#ifndef VKE_MIPCHAIN_H
#define VKE_MIPCHAIN_H

#include "ImageFile.h"
#include "MipFormat.h"
#include "TextureCompression.h"
#include "utilities/JobPool.h"
#include <algorithm>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <string>
#include <vector>

namespace vke {

  class DerivedDataCache;

  // The mip levels of a 2D texture and which of them the GPU keeps, on the CPU. Engine independent: checked by the
  // mipChain headless test.

  inline constexpr uint32_t s_mipTexelBytes = 4;

  // Of how files are decoded and levels are made: another for every change that gives other texels, a new stb_image
  // included, since the levels made before are kept in the derived data cache (MipCache.h)
  inline constexpr uint32_t s_mipChainVersion = 1;

  // The largest side of the finest level a texture never goes without
  inline constexpr uint32_t s_mipFloorExtent = 64;

  // How a texture's color channels are stored, which decides the space they are averaged in. Alpha is always linear.
  // data: not colors, so every channel is averaged alone, whatever alpha holds.
  enum class MipEncoding : uint8_t { linear, srgb, data };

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

  // A level smaller than a block still takes one
  [[nodiscard]] constexpr uint64_t mipLevelBytes(const uint32_t width,
                                                 const uint32_t height,
                                                 const uint32_t level,
                                                 const MipFormat format = MipFormat::rgba8)
  {
    const TexelBlock block = texelBlock(format);

    return static_cast<uint64_t>(block.count(mipExtent(width, level))) * block.count(mipExtent(height, level)) *
           block.bytes;
  }

  // The bytes of the coarsest levelCount levels of a width x height texture's chain
  [[nodiscard]] constexpr uint64_t mipTailBytes(const uint32_t width,
                                                const uint32_t height,
                                                const uint32_t levelCount,
                                                const MipFormat format = MipFormat::rgba8)
  {
    const uint32_t levels = mipLevelCount(width, height);
    uint64_t bytes = 0;

    for (uint32_t level = levels - std::min(levelCount, levels); level < levels; ++level)
    {
      bytes += mipLevelBytes(width, height, level, format);
    }

    return bytes;
  }

  // Rows of a level
  struct MipRowRange {
    uint32_t first = 0;
    uint32_t count = 0;
  };

  // Writes rows of the level below a width x height RGBA8 one, which starts at destination: every texel is the average
  // of the area it covers, also where an odd size makes that two and a half texels. With weighColorByAlpha a texel's
  // color counts by its alpha, so what a transparent texel hides does not show at the edges of a cutout, except where
  // all of them are transparent.
  void downsampleMip(const unsigned char* source,
                     uint32_t width,
                     uint32_t height,
                     MipEncoding encoding,
                     bool weighColorByAlpha,
                     MipRowRange rows,
                     unsigned char* destination);

  inline constexpr uint32_t s_allMips = std::numeric_limits<uint32_t>::max();

  // Which levels of a chain something needs, counted from the coarsest
  struct MipsNeeded {
    // At least those of the floor count, and at most all
    uint32_t levels = s_allMips;
    // Of them, the coarsest that it has already
    uint32_t resident = 0;
    // The largest side and the most bytes of all levels together, each beside the floor, which is always needed. 0: as
    // large as they are.
    uint32_t maxExtent = 0;
    uint64_t maxBytes = std::numeric_limits<uint64_t>::max();
    // The same for levels that are uncompressed only until they are replaced by compressed ones
    uint64_t maxInterimBytes = std::numeric_limits<uint64_t>::max();
  };

  // How many levels of a width x height texture that is when they are stored in the format, counted from the coarsest
  [[nodiscard]] constexpr uint32_t neededMipLevels(const uint32_t width,
                                                   const uint32_t height,
                                                   const MipsNeeded& needed,
                                                   const MipFormat format = MipFormat::rgba8)
  {
    const uint32_t levels = mipLevelCount(width, height);
    const uint32_t floor = mipFloorCount(width, height);
    uint32_t count = std::clamp(needed.levels, floor, levels);

    const auto tooLarge = [&] {
      return (needed.maxExtent > 0 && mipExtent(std::max(width, height), levels - count) > needed.maxExtent) ||
             mipTailBytes(width, height, count, format) > needed.maxBytes;
    };

    while (count > floor && tooLarge())
    {
      --count;
    }

    return count;
  }

  // How the levels of a chain are made
  struct MipWork {
    // Shares the work with the calling thread. Null: that does it alone, as on a worker, which has others beside it.
    JobPool* pool = nullptr;
    // Of what is shared: before everything else where a thread waits for it
    int priority = std::numeric_limits<int>::max();
    // Looked at before decoding and before each level. A decode that has begun runs to its end.
    const CancellationToken* cancellation = nullptr;
    // A chain that was read from the cache has only these; one made from the image has every level
    MipsNeeded needed;
    // Gives levels that must be made uncompressed, whatever the source says, and leaves it to a later call to make and
    // cache the compressed ones
    bool interim = false;
    // Whether levels that had to be made go to the cache
    bool stores = true;

    [[nodiscard]] bool isCancelled() const
    {
      return cancellation != nullptr && cancellation->isCancelled();
    }
  };

  // Levels that follow each other, stored without gaps from the coarsest to the finest
  struct StoredMips {
    // Of level 0, which need not be there
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t finestLevel = 0;
    uint32_t levelCount = 0;
    MipFormat format = MipFormat::rgba8;
    std::unique_ptr<unsigned char[]> texels;
  };

  // An image and the levels under it down to 1x1, or some of these levels, tightly packed. The texels never change,
  // and copies share them.
  class MipChain {
  public:
    MipChain() = default;

    explicit MipChain(StoredMips stored);

    // Colors are weighed by alpha unless the image has the same alpha everywhere; data never is. Empty when cancelled.
    MipChain(ImageFile image,
             MipEncoding encoding,
             const MipWork& work = {});

    [[nodiscard]] bool empty() const;

    [[nodiscard]] uint32_t getWidth() const;

    [[nodiscard]] uint32_t getHeight() const;

    // Of the whole chain
    [[nodiscard]] uint32_t getLevelCount() const;

    [[nodiscard]] MipFormat getFormat() const;

    // Whether every texel's alpha is 255, for a chain made from an image
    [[nodiscard]] bool isOpaque() const;

    // The finest level that is there, 0 in a chain made from an image
    [[nodiscard]] uint32_t getFinestLevel() const;

    // Only for a level that is there
    [[nodiscard]] const unsigned char* getLevel(uint32_t level) const;

    // Of the levels that are there
    [[nodiscard]] uint64_t byteCount() const;

    // Keeps the texels alive
    [[nodiscard]] std::shared_ptr<const void> getOwner() const;

  private:
    struct Texels {
      // Level 0, as decoded
      ImageFile image;

      // The others, one after another from level 1 on
      std::unique_ptr<unsigned char[]> coarser;
    };

    uint32_t m_width = 0;
    uint32_t m_height = 0;
    uint32_t m_finestLevel = 0;
    MipFormat m_format = MipFormat::rgba8;
    bool m_opaque = false;

    std::shared_ptr<const void> m_texels;

    // Of the levels that are there, from the finest on
    std::vector<const unsigned char*> m_levels;

    void makeLevel(uint32_t level,
                   MipEncoding encoding,
                   bool weighColorByAlpha,
                   const MipWork& work,
                   unsigned char* destination) const;

    void clear();
  };

  // Where a texture's levels come from when the GPU needs them again after they were dropped.
  struct TextureSource {
    // The file it was loaded from, which is decoded again unless the cache has its levels
    std::string path;
    // The size it must have, or 0 before it was read for the first time
    uint32_t width = 0;
    uint32_t height = 0;
    // Null: the file is decoded every time
    std::shared_ptr<DerivedDataCache> cache;
    TextureCompression compression = TextureCompression::none;
    // What its levels are in once they are compressed, which it must stay like the size
    MipFormat format = MipFormat::rgba8;
  };

  // What the source's levels should be in, going by some of them
  [[nodiscard]] MipFormat finalMipFormat(const TextureSource& source,
                                         const MipChain& chain);

  // Reads the levels that are needed from the source's cache, or else its file and makes all of them, which it hands to
  // the cache; the one place textures get them from. They are compressed as the source says. Without a cache only those
  // needed are. May run on any thread. Throws as loadImageFile does, and std::runtime_error when the size or the format
  // is not the source's. Empty when cancelled.
  [[nodiscard]] MipChain loadMipChain(const TextureSource& source,
                                      uint32_t maxDimension,
                                      MipEncoding encoding,
                                      const MipWork& work = {});

} // namespace vke

#endif //VKE_MIPCHAIN_H
