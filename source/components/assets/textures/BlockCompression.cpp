#include "BlockCompression.h"
#include "utilities/ParallelFor.h"
// stb_dxt calls memcpy without including it
#include <string.h>
#define STB_DXT_IMPLEMENTATION
#include <stb_dxt.h>
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstring>
#include <memory>
#include <utility>

namespace vke {

  namespace {

    constexpr uint32_t s_blockExtent = 4;

    // Texels of a part worth handing to another thread, about a millisecond of work
    constexpr uint32_t s_bandTexels = 64 * 1024;

    using BlockTexels = std::array<unsigned char, s_blockExtent * s_blockExtent * s_mipTexelBytes>;

    void gatherBlock(const unsigned char* texels,
                     const uint32_t width,
                     const uint32_t height,
                     const uint32_t left,
                     const uint32_t top,
                     BlockTexels& block)
    {
      const size_t rowBytes = static_cast<size_t>(width) * s_mipTexelBytes;
      unsigned char* destination = block.data();

      for (uint32_t y = 0; y < s_blockExtent; ++y)
      {
        const unsigned char* row = texels + std::min(top + y, height - 1) * rowBytes;

        for (uint32_t x = 0; x < s_blockExtent; ++x)
        {
          std::memcpy(destination, row + static_cast<size_t>(std::min(left + x, width - 1)) * s_mipTexelBytes,
                      s_mipTexelBytes);
          destination += s_mipTexelBytes;
        }
      }
    }

    // One level of a chain, into blocks that start at destination
    void compressLevel(const MipChain& chain,
                       const uint32_t level,
                       const MipFormat format,
                       const MipWork& work,
                       unsigned char* destination)
    {
      const unsigned char* texels = chain.getLevel(level);
      const uint32_t width = mipExtent(chain.getWidth(), level);
      const uint32_t height = mipExtent(chain.getHeight(), level);
      const uint32_t blockRows = texelBlock(format).count(height);
      const uint32_t bandRows = std::max(s_bandTexels / (width * s_blockExtent), 1u);
      const uint32_t bands = (blockRows + bandRows - 1) / bandRows;

      const auto compressBand = [&](const uint32_t band) {
        if (!work.isCancelled())
        {
          const uint32_t first = band * bandRows;

          compressRows(texels, width, height, format, BlockQuality::normal,
                       { .first = first, .count = std::min(bandRows, blockRows - first) }, destination);
        }
      };

      if (work.pool != nullptr && bands > 1)
      {
        parallelFor(*work.pool, bands, work.priority, compressBand);
        return;
      }

      for (uint32_t band = 0; band < bands; ++band)
      {
        compressBand(band);
      }
    }

  } // namespace

  void compressRows(const unsigned char* texels,
                    const uint32_t width,
                    const uint32_t height,
                    const MipFormat format,
                    const BlockQuality quality,
                    const MipRowRange blockRows,
                    unsigned char* destination)
  {
    const TexelBlock block = texelBlock(format);
    const uint32_t columns = block.count(width);
    const int alpha = format == MipFormat::bc3 ? 1 : 0;
    const int mode = quality == BlockQuality::high ? STB_DXT_HIGHQUAL : STB_DXT_NORMAL;
    // The encoder compares whole texels
    alignas(uint32_t) BlockTexels blockTexels;

    destination += static_cast<size_t>(blockRows.first) * columns * block.bytes;

    for (uint32_t row = blockRows.first; row < blockRows.first + blockRows.count; ++row)
    {
      for (uint32_t column = 0; column < columns; ++column)
      {
        gatherBlock(texels, width, height, column * s_blockExtent, row * s_blockExtent, blockTexels);
        stb_compress_dxt_block(destination, blockTexels.data(), alpha, mode);
        destination += block.bytes;
      }
    }
  }

  MipChain compressMips(const MipChain& chain,
                        const MipFormat format,
                        const uint32_t levelCount,
                        const MipWork& work)
  {
    const uint32_t width = chain.getWidth();
    const uint32_t height = chain.getHeight();
    const uint32_t finest = chain.getLevelCount() - levelCount;

    StoredMips stored {
      .width = width,
      .height = height,
      .finestLevel = finest,
      .levelCount = levelCount,
      .format = format,
      // Not value initialized, as every byte is written below
      .texels = std::unique_ptr<unsigned char[]>(
        new unsigned char[static_cast<size_t>(mipTailBytes(width, height, levelCount, format))])
    };

    unsigned char* destination = stored.texels.get();

    for (uint32_t level = chain.getLevelCount(); level-- > finest;)
    {
      compressLevel(chain, level, format, work, destination);
      destination += mipLevelBytes(width, height, level, format);
    }

    return work.isCancelled() ? MipChain {} : MipChain(std::move(stored));
  }

} // namespace vke
