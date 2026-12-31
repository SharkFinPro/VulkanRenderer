#include "MipChain.h"
#include "BlockCompression.h"
#include "MipCache.h"
#include "utilities/ParallelFor.h"
#include <array>
#include <atomic>
#include <cmath>
#include <cstring>
#include <optional>
#include <stdexcept>
#include <utility>

namespace vke {

  namespace {

    // Enough of a level to be worth handing to another thread
    constexpr size_t s_bandBytes = 256 * 1024;

    // The source texels a destination texel covers along one axis, and how much of it each makes up
    struct Taps {
      uint32_t first = 0;
      uint32_t count = 1;
      std::array<float, 3> weights { 1.0f, 0.0f, 0.0f };
    };

    // Linear values of the 256 stored ones, and stored values of 65536 linear ones
    struct SrgbTables {
      std::array<float, 256> toLinear {};
      std::array<unsigned char, 65536> toStored {};

      SrgbTables()
      {
        for (size_t i = 0; i < toLinear.size(); ++i)
        {
          const float stored = static_cast<float>(i) / 255.0f;

          toLinear[i] = stored <= 0.04045f ? stored / 12.92f : std::pow((stored + 0.055f) / 1.055f, 2.4f);
        }

        for (size_t i = 0; i < toStored.size(); ++i)
        {
          const float linear = static_cast<float>(i) / 65535.0f;
          const float stored = linear <= 0.0031308f ? linear * 12.92f
                                                    : 1.055f * std::pow(linear, 1.0f / 2.4f) - 0.055f;

          toStored[i] = static_cast<unsigned char>(stored * 255.0f + 0.5f);
        }
      }
    };

    const SrgbTables& srgbTables()
    {
      static const SrgbTables tables;

      return tables;
    }

    struct Color {
      float r = 0.0f;
      float g = 0.0f;
      float b = 0.0f;

      void add(const Color& color,
               const float weight)
      {
        r += color.r * weight;
        g += color.g * weight;
        b += color.b * weight;
      }
    };

    // Colors from 0 to 1 in the space they are averaged in
    struct LinearCodec {
      [[nodiscard]] static float decode(const unsigned char stored)
      {
        return static_cast<float>(stored) / 255.0f;
      }

      [[nodiscard]] static unsigned char encode(const float value)
      {
        return static_cast<unsigned char>(std::min(value, 1.0f) * 255.0f + 0.5f);
      }
    };

    struct SrgbCodec {
      const SrgbTables& tables = srgbTables();

      [[nodiscard]] float decode(const unsigned char stored) const
      {
        return tables.toLinear[stored];
      }

      [[nodiscard]] unsigned char encode(const float value) const
      {
        return tables.toStored[static_cast<size_t>(std::min(value, 1.0f) * 65535.0f + 0.5f)];
      }
    };

    // An even size halves into pairs, and an odd one of 2n + 1 into n parts of 2 + 1/n texels, whose outer two are cut
    std::vector<Taps> makeTaps(const uint32_t size)
    {
      const uint32_t count = mipExtent(size, 1);
      std::vector<Taps> taps(count);

      for (uint32_t i = 0; size > 1 && i < count; ++i)
      {
        if (size % 2 == 0)
        {
          taps[i] = { .first = 2 * i, .count = 2, .weights = { 0.5f, 0.5f, 0.0f } };
          continue;
        }

        const auto whole = static_cast<float>(size);

        taps[i] = {
          .first = 2 * i,
          .count = 3,
          .weights = {
            static_cast<float>(count - i) / whole,
            static_cast<float>(count) / whole,
            static_cast<float>(i + 1) / whole
          }
        };
      }

      return taps;
    }

    struct SourceLevel {
      const unsigned char* texels;
      size_t rowBytes;
    };

    template <typename Codec>
    void averageTexel(const SourceLevel& source,
                      const Taps& across,
                      const Taps& down,
                      const Codec& codec,
                      const bool weighColorByAlpha,
                      unsigned char* destination)
    {
      Color plain;
      Color weighed;
      float alpha = 0.0f;

      for (uint32_t y = 0; y < down.count; ++y)
      {
        const unsigned char* texel = source.texels + (down.first + y) * source.rowBytes +
                                     static_cast<size_t>(across.first) * s_mipTexelBytes;

        for (uint32_t x = 0; x < across.count; ++x, texel += s_mipTexelBytes)
        {
          const float weight = across.weights[x] * down.weights[y];
          const float texelAlpha = weight * LinearCodec::decode(texel[3]);
          const Color color { codec.decode(texel[0]), codec.decode(texel[1]), codec.decode(texel[2]) };

          plain.add(color, weight);
          weighed.add(color, texelAlpha);
          alpha += texelAlpha;
        }
      }

      const bool weigh = weighColorByAlpha && alpha > 0.0f;
      const Color& sum = weigh ? weighed : plain;
      const float scale = weigh ? 1.0f / alpha : 1.0f;

      destination[0] = codec.encode(sum.r * scale);
      destination[1] = codec.encode(sum.g * scale);
      destination[2] = codec.encode(sum.b * scale);
      destination[3] = LinearCodec::encode(alpha);
    }

    template <typename Codec>
    void downsampleByTaps(const SourceLevel& source,
                          const uint32_t width,
                          const uint32_t height,
                          const Codec& codec,
                          const bool weighColorByAlpha,
                          const MipRowRange& rows,
                          unsigned char* destination)
    {
      const std::vector<Taps> across = makeTaps(width);
      const std::vector<Taps> down = makeTaps(height);

      for (uint32_t row = rows.first; row < rows.first + rows.count; ++row)
      {
        for (const Taps& taps : across)
        {
          averageTexel(source, taps, down[row], codec, weighColorByAlpha, destination);
          destination += s_mipTexelBytes;
        }
      }
    }

    [[nodiscard]] uint64_t readTexelPair(const unsigned char* texels)
    {
      uint64_t pair;
      std::memcpy(&pair, texels, sizeof(pair));

      return pair;
    }

    // The mean of 2x2 texels, given as the pairs above each other, rounded to nearest: four channels at once in 16-bit
    // lanes
    [[nodiscard]] uint32_t averagePairs(const uint64_t top,
                                        const uint64_t bottom)
    {
      constexpr uint64_t lanes = 0x00FF00FF00FF00FFull;
      constexpr uint32_t halfLanes = 0x00FF00FFu;
      constexpr uint32_t half = 0x00020002u;

      const uint64_t even = (top & lanes) + (bottom & lanes);
      const uint64_t odd = ((top >> 8) & lanes) + ((bottom >> 8) & lanes);
      const uint32_t evenSum = static_cast<uint32_t>(even) + static_cast<uint32_t>(even >> 32) + half;
      const uint32_t oddSum = static_cast<uint32_t>(odd) + static_cast<uint32_t>(odd >> 32) + half;

      return ((evenSum >> 2) & halfLanes) | (((oddSum >> 2) & halfLanes) << 8);
    }

    // The same with every color weighed by its alpha. The alphas must not all be 0.
    void averageWeighed(const unsigned char* top,
                        const unsigned char* bottom,
                        unsigned char* destination)
    {
      const std::array<uint32_t, 4> alphas { top[3], top[7], bottom[3], bottom[7] };
      const uint32_t alpha = alphas[0] + alphas[1] + alphas[2] + alphas[3];
      const float scale = 1.0f / static_cast<float>(alpha);

      for (size_t channel = 0; channel < 3; ++channel)
      {
        const uint32_t sum = top[channel] * alphas[0] + top[channel + 4] * alphas[1] +
                             bottom[channel] * alphas[2] + bottom[channel + 4] * alphas[3];

        destination[channel] = static_cast<unsigned char>(static_cast<float>(sum) * scale + 0.5f);
      }

      destination[3] = static_cast<unsigned char>((alpha + 2) >> 2);
    }

    // For what is stored linearly and has even sizes, which nearly every level has
    template <bool WeighColorByAlpha>
    void downsamplePairs(const SourceLevel& source,
                         const uint32_t width,
                         const MipRowRange& rows,
                         unsigned char* destination)
    {
      constexpr uint64_t alphas = 0xFF000000FF000000ull;

      for (uint32_t row = rows.first; row < rows.first + rows.count; ++row)
      {
        const unsigned char* top = source.texels + static_cast<size_t>(row) * 2 * source.rowBytes;
        const unsigned char* bottom = top + source.rowBytes;

        for (uint32_t x = 0; x < width; x += 2)
        {
          const uint64_t topPair = readTexelPair(top);
          const uint64_t bottomPair = readTexelPair(bottom);

          // One alpha weighs all alike. Most texels of a cutout are clear or opaque among their like.
          const bool sameAlpha = !WeighColorByAlpha || (((topPair ^ bottomPair) & alphas) == 0 && top[3] == top[7]);

          if (sameAlpha)
          {
            const uint32_t texel = averagePairs(topPair, bottomPair);
            std::memcpy(destination, &texel, sizeof(texel));
          }
          else
          {
            averageWeighed(top, bottom, destination);
          }

          top += sizeof(topPair);
          bottom += sizeof(bottomPair);
          destination += s_mipTexelBytes;
        }
      }
    }

    // Calls work(MipRowRange) for all of the rows, in parts that the pool's threads share, if there is one
    template <typename F>
    void forEachBand(const MipWork& how,
                     const uint32_t rows,
                     const size_t rowBytes,
                     F&& work)
    {
      const auto bandRows = static_cast<uint32_t>(std::max<size_t>(s_bandBytes / rowBytes, 1));
      const uint32_t bands = (rows + bandRows - 1) / bandRows;

      if (how.pool == nullptr || bands < 2)
      {
        work(MipRowRange { .first = 0, .count = rows });
        return;
      }

      parallelFor(*how.pool, bands, how.priority, [&](const uint32_t band) {
        const uint32_t first = band * bandRows;

        work(MipRowRange { .first = first, .count = std::min(bandRows, rows - first) });
      });
    }

    // Whether every texel of a row has the alpha
    [[nodiscard]] bool rowHasAlpha(const unsigned char* texels,
                                   const size_t rowBytes,
                                   const unsigned char alpha)
    {
      // Without a branch per texel, which would keep the compiler from vectorizing it
      unsigned char difference = 0;

      for (size_t i = 3; i < rowBytes; i += s_mipTexelBytes)
      {
        difference = static_cast<unsigned char>(difference | (texels[i] ^ alpha));
      }

      return difference == 0;
    }

    [[nodiscard]] bool hasOneAlpha(const ImageFile& image,
                                   const MipWork& how)
    {
      if (!image.hasAlpha)
      {
        return true;
      }

      const unsigned char* texels = image.pixels.get();
      const size_t rowBytes = static_cast<size_t>(image.width) * s_mipTexelBytes;
      std::atomic<bool> same { true };

      forEachBand(how, image.height, rowBytes, [&](const MipRowRange rows) {
        for (uint32_t row = rows.first; row < rows.first + rows.count && same.load(std::memory_order_relaxed); ++row)
        {
          if (!rowHasAlpha(texels + row * rowBytes, rowBytes, texels[3]))
          {
            same.store(false, std::memory_order_relaxed);
          }
        }
      });

      return same;
    }

    void requireFormat(const TextureSource& source,
                       const MipFormat format)
    {
      if (source.width != 0 && source.compression != TextureCompression::none && format != source.format)
      {
        throw std::runtime_error("Image " + source.path + " is no longer as opaque as when it was loaded");
      }
    }

    void requireSize(const TextureSource& source,
                     const uint32_t width,
                     const uint32_t height)
    {
      if (source.width != 0 && (width != source.width || height != source.height))
      {
        throw std::runtime_error("Image " + source.path + " no longer has the size it was loaded with");
      }
    }

  } // namespace

  void downsampleMip(const unsigned char* source,
                     const uint32_t width,
                     const uint32_t height,
                     const MipEncoding encoding,
                     const bool weighColorByAlpha,
                     const MipRowRange rows,
                     unsigned char* destination)
  {
    const SourceLevel level { source, static_cast<size_t>(width) * s_mipTexelBytes };
    unsigned char* firstRow = destination + static_cast<size_t>(rows.first) * mipExtent(width, 1) * s_mipTexelBytes;

    if (encoding == MipEncoding::srgb)
    {
      downsampleByTaps(level, width, height, SrgbCodec {}, weighColorByAlpha, rows, firstRow);
    }
    else if (width % 2 != 0 || height % 2 != 0)
    {
      downsampleByTaps(level, width, height, LinearCodec {}, weighColorByAlpha, rows, firstRow);
    }
    else if (weighColorByAlpha)
    {
      downsamplePairs<true>(level, width, rows, firstRow);
    }
    else
    {
      downsamplePairs<false>(level, width, rows, firstRow);
    }
  }

  MipChain::MipChain(StoredMips stored)
    : m_width(stored.width),
      m_height(stored.height),
      m_finestLevel(stored.finestLevel),
      m_format(stored.format),
      m_levels(stored.levelCount)
  {
    const unsigned char* texels = stored.texels.get();

    for (uint32_t i = stored.levelCount; i-- > 0;)
    {
      m_levels[i] = texels;
      texels += mipLevelBytes(m_width, m_height, m_finestLevel + i, m_format);
    }

    m_texels = std::shared_ptr<const unsigned char[]>(std::move(stored.texels));
  }

  MipChain::MipChain(ImageFile image,
                     const MipEncoding encoding,
                     const MipWork& work)
    : m_width(image.width),
      m_height(image.height)
  {
    const uint32_t levels = getLevelCount();
    const uint64_t coarserBytes = mipTailBytes(m_width, m_height, levels) - image.byteCount();
    const bool oneAlpha = hasOneAlpha(image, work);
    const bool weighColorByAlpha = !oneAlpha && encoding != MipEncoding::data;

    m_opaque = oneAlpha && image.pixels.get()[3] == 255;

    const auto texels = std::make_shared<Texels>();
    texels->image = std::move(image);
    // Not value initialized, as every byte is written below
    texels->coarser.reset(new unsigned char[static_cast<size_t>(coarserBytes)]);

    m_texels = texels;
    m_levels.reserve(levels);
    m_levels.push_back(texels->image.pixels.get());

    unsigned char* destination = texels->coarser.get();

    for (uint32_t level = 1; level < levels; ++level)
    {
      if (work.isCancelled())
      {
        clear();
        return;
      }

      makeLevel(level, encoding, weighColorByAlpha, work, destination);
      m_levels.push_back(destination);

      destination += mipLevelBytes(m_width, m_height, level);
    }
  }

  void MipChain::clear()
  {
    m_texels.reset();
    m_levels.clear();
  }

  void MipChain::makeLevel(const uint32_t level,
                           const MipEncoding encoding,
                           const bool weighColorByAlpha,
                           const MipWork& work,
                           unsigned char* destination) const
  {
    const unsigned char* source = getLevel(level - 1);
    const uint32_t width = mipExtent(m_width, level - 1);
    const uint32_t height = mipExtent(m_height, level - 1);
    const size_t rowBytes = static_cast<size_t>(mipExtent(m_width, level)) * s_mipTexelBytes;

    forEachBand(work, mipExtent(m_height, level), rowBytes, [&](const MipRowRange rows) {
      downsampleMip(source, width, height, encoding, weighColorByAlpha, rows, destination);
    });
  }

  bool MipChain::empty() const
  {
    return m_levels.empty();
  }

  uint32_t MipChain::getWidth() const
  {
    return m_width;
  }

  uint32_t MipChain::getHeight() const
  {
    return m_height;
  }

  uint32_t MipChain::getLevelCount() const
  {
    return mipLevelCount(m_width, m_height);
  }

  MipFormat MipChain::getFormat() const
  {
    return m_format;
  }

  bool MipChain::isOpaque() const
  {
    return m_opaque;
  }

  uint32_t MipChain::getFinestLevel() const
  {
    return m_finestLevel;
  }

  const unsigned char* MipChain::getLevel(const uint32_t level) const
  {
    return m_levels[level - m_finestLevel];
  }

  uint64_t MipChain::byteCount() const
  {
    const auto count = static_cast<uint32_t>(m_levels.size());
    const uint32_t coarser = getLevelCount() - m_finestLevel - count;

    return mipTailBytes(m_width, m_height, coarser + count, m_format) - mipTailBytes(m_width, m_height, coarser, m_format);
  }

  std::shared_ptr<const void> MipChain::getOwner() const
  {
    return m_texels;
  }

  MipFormat finalMipFormat(const TextureSource& source,
                           const MipChain& chain)
  {
    if (chain.getFormat() != MipFormat::rgba8)
    {
      return chain.getFormat();
    }

    return chooseMipFormat(source.compression,
                           mipTailBytes(chain.getWidth(), chain.getHeight(), chain.getLevelCount()), chain.isOpaque());
  }

  // Compresses and stores a chain that was just made as far as its source asks for that
  static MipChain finishChain(MipChain chain,
                              const TextureSource& source,
                              const std::optional<CacheKey>& key,
                              const MipEncoding encoding,
                              const MipWork& work)
  {
    const MipFormat format = finalMipFormat(source, chain);
    requireFormat(source, format);

    const bool compresses = format != MipFormat::rgba8;

    if (compresses && work.interim)
    {
      return chain;
    }

    if (compresses)
    {
      // The cache takes whole chains only
      const uint32_t levels = key && work.stores ? chain.getLevelCount()
                                  : neededMipLevels(chain.getWidth(), chain.getHeight(), work.needed, format);

      chain = compressMips(chain, format, levels, work);
    }

    if (key && work.stores && !chain.empty())
    {
      cacheMips(source, *key, encoding, chain);
    }

    return chain;
  }

  MipChain loadMipChain(const TextureSource& source,
                        const uint32_t maxDimension,
                        const MipEncoding encoding,
                        const MipWork& work)
  {
    if (work.isCancelled())
    {
      return {};
    }

    // Of the file before it is read
    const std::optional<CacheKey> key = source.cache ? mipCacheKey(source.path, encoding, source.compression)
                                                     : std::nullopt;

    if (MipChain cached = key ? readCachedMips(source, *key, maxDimension, work.needed) : MipChain {}; !cached.empty())
    {
      return cached;
    }

    ImageFile image = loadImageFile(source.path, maxDimension);
    requireSize(source, image.width, image.height);

    MipChain chain(std::move(image), encoding, work);

    return chain.empty() ? MipChain {} : finishChain(std::move(chain), source, key, encoding, work);
  }

} // namespace vke
