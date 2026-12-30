// Headless checks of how textures are compressed: which format they get, the sizes of its blocks and levels, what the
// encoder makes of known texels, and that loadMipChain compresses what the source says. No engine, no GPU: ctest runs
// this. blockCompression --time PATH... times both qualities on image files and says how near the texels stay.
#include "BlockDecoder.h"
#include "components/assets/textures/BlockCompression.h"
#include "components/assets/textures/MipChain.h"
#include "components/assets/textures/MipVulkanFormat.h"
#include "utilities/JobPool.h"
#include "utilities/UploadSchedule.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

  using vke::MipChain;
  using vke::MipEncoding;
  using vke::MipFormat;
  using vke::TextureCompression;

  int g_checks = 0;
  int g_failures = 0;

  void check(const bool condition,
             const char* name)
  {
    ++g_checks;

    if (!condition)
    {
      ++g_failures;
      std::cout << "FAIL: " << name << '\n';
    }
  }

  template <typename F>
  vke::ImageFile makeImage(const uint32_t width,
                           const uint32_t height,
                           F&& texelAt)
  {
    vke::ImageFile image;
    image.width = width;
    image.height = height;
    // Freed by ImageFile as stb's, which allocates with malloc
    image.pixels.reset(static_cast<unsigned char*>(std::malloc(static_cast<size_t>(image.byteCount()))));

    for (uint32_t y = 0; y < height; ++y)
    {
      for (uint32_t x = 0; x < width; ++x)
      {
        const Texel texel = texelAt(x, y);
        unsigned char* destination = image.pixels.get() + (static_cast<size_t>(y) * width + x) * 4;

        std::ranges::transform(texel, destination, [](const int value) { return static_cast<unsigned char>(value); });
      }
    }

    return image;
  }

  template <typename F>
  MipChain makeChain(const uint32_t width,
                     const uint32_t height,
                     F&& texelAt)
  {
    return MipChain(makeImage(width, height, texelAt), MipEncoding::linear);
  }

  Texel gradient(const uint32_t x,
                 const uint32_t y)
  {
    return { static_cast<int>(x % 256), static_cast<int>(y % 256), static_cast<int>((x + y) / 2 % 256), 255 };
  }

  Texel fading(const uint32_t x,
               const uint32_t y)
  {
    Texel texel = gradient(x, y);
    texel[3] = static_cast<int>((x * 2 + y) % 256);

    return texel;
  }

  // The largest difference of a channel between a level and what its blocks decode to
  int largestError(const MipChain& chain,
                   const MipChain& compressed,
                   const uint32_t level)
  {
    const std::vector<unsigned char> decoded = decodeLevel(compressed, level);
    int largest = 0;

    for (size_t i = 0; i < decoded.size(); ++i)
    {
      largest = std::max(largest, std::abs(decoded[i] - chain.getLevel(level)[i]));
    }

    return largest;
  }

  void checkFormats()
  {
    constexpr uint64_t large = vke::s_smallMipBytes;
    constexpr auto fast = TextureCompression::fast;

    check(vke::chooseMipFormat(TextureCompression::none, large, true) == MipFormat::rgba8, "none compresses nothing");
    check(vke::chooseMipFormat(fast, large, true) == MipFormat::bc1, "an opaque texture has BC1");
    check(vke::chooseMipFormat(fast, large, false) == MipFormat::bc3, "one with alpha BC3");
    check(vke::chooseMipFormat(fast, large - 1, true) == MipFormat::rgba8, "a small one stays as it is");
    check(vke::usableCompression(fast, false) == TextureCompression::none, "as do all where the device has no such format");
    check(vke::usableCompression(fast, true) == fast, "but not where it does");

    check(vke::vulkanFormat(MipFormat::rgba8, MipEncoding::linear) == vk::Format::eR8G8B8A8Unorm, "linear texels");
    check(vke::vulkanFormat(MipFormat::rgba8, MipEncoding::srgb) == vk::Format::eR8G8B8A8Srgb, "sRGB texels");
    check(vke::vulkanFormat(MipFormat::bc1, MipEncoding::linear) == vk::Format::eBc1RgbUnormBlock, "linear BC1");
    check(vke::vulkanFormat(MipFormat::bc1, MipEncoding::srgb) == vk::Format::eBc1RgbSrgbBlock, "sRGB BC1");
    check(vke::vulkanFormat(MipFormat::bc3, MipEncoding::linear) == vk::Format::eBc3UnormBlock, "linear BC3");
    check(vke::vulkanFormat(MipFormat::bc3, MipEncoding::srgb) == vk::Format::eBc3SrgbBlock, "sRGB BC3");
  }

  void checkSizes()
  {
    check(vke::uncompressedTimes(MipFormat::bc1) == 8 && vke::uncompressedTimes(MipFormat::bc3) == 4 &&
          vke::uncompressedTimes(MipFormat::rgba8) == 1, "how much smaller each format is");

    check(vke::mipLevelBytes(4096, 4096, 0, MipFormat::bc1) == 8 * 1024 * 1024, "a level of BC1");
    check(vke::mipLevelBytes(4096, 4096, 0, MipFormat::bc3) == 16 * 1024 * 1024, "and of BC3");
    check(vke::mipLevelBytes(4096, 4096, 10, MipFormat::bc1) == 8, "4 x 4 texels are one block");
    check(vke::mipLevelBytes(4096, 4096, 11, MipFormat::bc1) == 8, "2 x 2 too");
    check(vke::mipLevelBytes(4096, 4096, 12, MipFormat::bc3) == 16, "and a single one");
    check(vke::mipLevelBytes(613, 203, 0, MipFormat::bc1) == 154 * 51 * 8, "a part of a block at the edge counts whole");
    check(vke::mipLevelBytes(613, 203, 1, MipFormat::bc3) == 77 * 26 * 16, "in every level");
    check(vke::mipLevelBytes(613, 203, 7, MipFormat::bc3) == 16, "4 x 1 texels are one block");
    check(vke::mipLevelBytes(1, 37, 0, MipFormat::bc1) == 10 * 8, "a row of texels one block wide");

    check(vke::mipTailBytes(16, 16, 5, MipFormat::bc1) == (16 + 4 + 1 + 1 + 1) * 8, "bytes of a chain");
    check(vke::mipTailBytes(16, 16, 3, MipFormat::bc3) == 3 * 16, "bytes of its tail");

    constexpr vke::MipsNeeded needed { .maxBytes = 3 * 1024 * 1024 };
    check(vke::neededMipLevels(4096, 4096, needed) == 10 && vke::neededMipLevels(4096, 4096, needed, MipFormat::bc3) == 11 &&
          vke::neededMipLevels(4096, 4096, needed, MipFormat::bc1) == 12, "more levels fit when they are compressed");
  }

  // Follows the rows a cursor gives for a compressed image, each of which is copied by itself
  class CopyFollower {
  public:
    CopyFollower(const uint32_t width,
                 const uint32_t height,
                 const uint32_t levels)
      : m_width(width), m_height(height), m_levels(levels)
    {}

    [[nodiscard]] bool follow(const uint64_t allowed)
    {
      vke::MipUploadCursor cursor(m_width, m_height, m_levels, m_block);
      const uint64_t total = cursor.remainingBytes();
      uint64_t expected = 0;
      uint64_t taken = 0;

      for (uint32_t i = 0; i < m_levels; ++i)
      {
        expected += vke::mipLevelBytes(m_width, m_height, i, MipFormat::bc3);
      }

      while (cursor.remainingBytes() > 0)
      {
        taken += cursor.take(allowed, [this](const vke::MipRows& rows) { add(rows); });
      }

      return m_valid && total == expected && taken == total && m_levels == 0;
    }

  private:
    vke::TexelBlock m_block = vke::texelBlock(MipFormat::bc3);
    uint32_t m_width;
    uint32_t m_height;
    // Those still to come, of which the next row is in the coarsest
    uint32_t m_levels;
    uint32_t m_row = 0;
    bool m_valid = true;

    void add(const vke::MipRows& rows)
    {
      const uint32_t level = m_levels - 1;
      const uint32_t end = rows.firstRow + rows.rowCount;
      const bool ends = end == vke::mipExtent(m_height, level);

      m_valid = m_valid && rows.level == level && rows.firstRow == m_row && rows.width == vke::mipExtent(m_width, level);
      m_valid = m_valid && isWholeBlocks(rows, ends) && hasBytes(rows);
      m_row = ends ? 0 : end;
      m_levels -= ends ? 1 : 0;
    }

    // Vulkan's rule for a copy: whole blocks, or up to the edge
    [[nodiscard]] static bool isWholeBlocks(const vke::MipRows& rows,
                                            const bool ends)
    {
      return rows.firstRow % 4 == 0 && (rows.rowCount % 4 == 0 || ends);
    }

    [[nodiscard]] bool hasBytes(const vke::MipRows& rows) const
    {
      const uint64_t rowBytes = uint64_t { m_block.count(rows.width) } * m_block.bytes;

      return rows.offset % m_block.bytes == 0 && rows.bytes == rowBytes * m_block.count(rows.rowCount) &&
             rows.levelOffset == rowBytes * (rows.firstRow / 4);
    }
  };

  bool copiesAreValid(const uint32_t width,
                      const uint32_t height,
                      const uint32_t levels,
                      const uint64_t allowed)
  {
    return CopyFollower(width, height, levels).follow(allowed);
  }

  void checkCopies()
  {
    check(copiesAreValid(256, 256, 9, uint64_t { 1 } << 40), "a chain in one part");
    check(copiesAreValid(256, 256, 9, 5000), "in many");
    check(copiesAreValid(613, 203, 10, 5000), "one whose sizes are no multiples of 4");
    check(copiesAreValid(1, 37, 6, 1), "one narrower than a block, a row of blocks at a time");
    check(copiesAreValid(37, 1, 6, 1), "and one lower");
  }

  void checkOpaque()
  {
    check(makeChain(64, 64, gradient).isOpaque(), "an image without alpha is opaque");
    check(!makeChain(64, 64, fading).isOpaque(), "one with alpha is not");
    check(!makeChain(64, 64, [](uint32_t, uint32_t) { return Texel { 9, 9, 9, 128 }; }).isOpaque(),
          "nor one that is as clear everywhere");
    check(!makeChain(301, 200, [](const uint32_t x, const uint32_t y) {
      return Texel { 9, 9, 9, x == 300 && y == 199 ? 254 : 255 };
    }).isOpaque(), "nor one with a single texel that is not");
  }

  MipChain compress(const MipChain& chain,
                    const MipFormat format)
  {
    return vke::compressMips(chain, format, chain.getLevelCount());
  }

  int solidError(const Texel& color,
                 const MipFormat format)
  {
    const MipChain chain = makeChain(8, 8, [&color](uint32_t, uint32_t) { return color; });

    return largestError(chain, compress(chain, format), 0);
  }

  void checkSolidColors()
  {
    check(solidError({ 0, 0, 0, 255 }, MipFormat::bc1) == 0, "black stays black");
    check(solidError({ 255, 255, 255, 255 }, MipFormat::bc1) == 0, "white stays white");
    check(solidError({ 255, 0, 0, 255 }, MipFormat::bc1) == 0, "red stays red");
    check(solidError({ 132, 130, 132, 255 }, MipFormat::bc1) == 0, "as does what an end of a block can be");
    check(solidError({ 255, 0, 255, 0 }, MipFormat::bc3) == 0, "the color under a clear texel stays too");

    int largest = 0;
    int largestAlpha = 0;

    for (int value = 0; value < 256; ++value)
    {
      largest = std::max(largest, solidError({ value, 255 - value, value, 255 }, MipFormat::bc1));
      largestAlpha = std::max(largestAlpha, solidError({ 0, 0, 0, value }, MipFormat::bc3));
    }

    check(largest <= 2, "any other solid color is off by 2 at most");
    check(largestAlpha == 0, "and a solid alpha is exact");
  }

  void checkGradients()
  {
    const MipChain opaque = makeChain(256, 256, gradient);
    const MipChain clear = makeChain(256, 256, [](const uint32_t x, const uint32_t y) {
      Texel texel = gradient(x, y);
      texel[3] = static_cast<int>((x + y) / 2);

      return texel;
    });

    check(largestError(opaque, compress(opaque, MipFormat::bc1), 0) <= 8, "a gradient stays near in BC1");
    check(largestError(clear, compress(clear, MipFormat::bc3), 0) <= 8, "and with its alpha in BC3");
  }

  // Alpha of a cutout: whole blocks clear or opaque, and edges through others
  void checkCutout()
  {
    const MipChain chain = makeChain(64, 64, [](const uint32_t x, const uint32_t y) {
      return Texel { 40, 120, 30, x + y < 60 ? 0 : 255 };
    });
    const std::vector<unsigned char> decoded = decodeLevel(compress(chain, MipFormat::bc3), 0);
    bool same = true;

    for (size_t i = 3; i < decoded.size(); i += 4)
    {
      same = same && decoded[i] == chain.getLevel(0)[i];
    }

    check(same, "a hard edge of the alpha stays where it is");
  }

  void checkOddSizes()
  {
    // Every texel beyond the edge would show if it took part
    const auto twoColors = [](const uint32_t x, uint32_t) { return x < 4 ? Texel { 0, 0, 0, 255 } : Texel { 255, 0, 0, 255 }; };

    for (const auto& [width, height] : { std::pair { 5u, 3u }, std::pair { 6u, 7u }, std::pair { 5u, 1u } })
    {
      const MipChain chain = makeChain(width, height, twoColors);

      check(largestError(chain, compress(chain, MipFormat::bc1), 0) == 0, "blocks over the edge repeat its texels");
    }

    const MipChain chain = makeChain(613, 203, [](const uint32_t x, const uint32_t y) {
      return Texel { static_cast<int>(x * 255 / 612), static_cast<int>(y * 255 / 202), 90, 255 };
    });
    const MipChain compressed = compress(chain, MipFormat::bc1);
    bool near = compressed.getLevelCount() == chain.getLevelCount() && compressed.getFinestLevel() == 0;

    // The coarser ones change too much from texel to texel for a bound to say anything
    for (uint32_t level = 0; level < 4; ++level)
    {
      near = near && largestError(chain, compressed, level) <= 16;
    }

    check(near, "each level is made of its own texels");
    check(compressed.byteCount() == vke::mipTailBytes(613, 203, 10, MipFormat::bc1), "and they take what they should");
  }

  bool sameBytes(const MipChain& a,
                 const MipChain& b)
  {
    const uint32_t coarsest = a.getLevelCount() - 1;

    return !a.empty() && !b.empty() && a.getFormat() == b.getFormat() && a.getFinestLevel() == b.getFinestLevel() &&
           a.byteCount() == b.byteCount() &&
           std::memcmp(a.getLevel(coarsest), b.getLevel(coarsest), static_cast<size_t>(a.byteCount())) == 0;
  }

  void checkWork()
  {
    const MipChain chain = makeChain(1000, 700, fading);
    vke::JobPool pool(4);

    check(sameBytes(compress(chain, MipFormat::bc3),
                    vke::compressMips(chain, MipFormat::bc3, chain.getLevelCount(), { .pool = &pool })),
          "threads that share the work make the same");

    const MipChain some = vke::compressMips(chain, MipFormat::bc3, 7);
    check(some.getFinestLevel() == 3 && some.byteCount() == vke::mipTailBytes(1000, 700, 7, MipFormat::bc3),
          "only the levels asked for are made");

    const vke::CancellationToken cancelled;
    cancelled.cancel();
    check(vke::compressMips(chain, MipFormat::bc3, 7, { .cancellation = &cancelled }).empty(), "and none when cancelled");
  }

  // An uncompressed TGA of a gradient, with alpha or opaque
  void writeTga(const std::filesystem::path& path,
                const uint32_t extent,
                const bool opaque)
  {
    const auto byte = [](const uint32_t value) { return static_cast<char>(static_cast<unsigned char>(value)); };
    std::string bytes(18, '\0');
    bytes[2] = 2;
    bytes[12] = byte(extent & 255);
    bytes[13] = byte(extent >> 8);
    bytes[14] = bytes[12];
    bytes[15] = bytes[13];
    bytes[16] = 32;
    bytes[17] = 8;

    for (uint32_t i = 0; i < extent * extent; ++i)
    {
      const Texel texel = fading(i % extent, i / extent);

      bytes += { byte(static_cast<uint32_t>(texel[2])), byte(static_cast<uint32_t>(texel[1])),
                 byte(static_cast<uint32_t>(texel[0])), byte(opaque ? 255 : static_cast<uint32_t>(texel[3])) };
    }

    std::ofstream(path, std::ios::binary | std::ios::trunc) << bytes;
  }

  template <typename F>
  bool throws(F&& call)
  {
    try
    {
      call();
    }
    catch (const std::runtime_error&)
    {
      return true;
    }

    return false;
  }

  void checkLoading(const std::filesystem::path& path)
  {
    writeTga(path, 256, true);

    const auto load = [](const vke::TextureSource& source,
                         const vke::MipWork& work = {}) {
      return vke::loadMipChain(source, 4096, MipEncoding::linear, work);
    };
    vke::TextureSource source { .path = path.string(), .compression = TextureCompression::fast };

    check(load({ .path = path.string() }).getFormat() == MipFormat::rgba8, "a source is not compressed unless it says so");
    check(load(source).getFormat() == MipFormat::bc1, "one that does is");
    check(load(source, { .needed = { .levels = 7 } }).getFinestLevel() == 2, "as far as it is needed");

    const MipChain interim = load(source, { .interim = true });
    check(interim.getFormat() == MipFormat::rgba8, "or later");
    check(vke::finalMipFormat(source, interim) == MipFormat::bc1, "with the format known already");

    source.width = 256;
    source.height = 256;
    source.format = MipFormat::bc1;
    check(!load(source).empty(), "the same image is loaded again");

    writeTga(path, 256, false);
    check(throws([&] { static_cast<void>(load(source)); }), "but not one that has another format by now");
    source.compression = TextureCompression::none;
    check(!load(source).empty(), "which says nothing when it is not compressed");

    writeTga(path, 64, true);
    check(load({ .path = path.string(), .compression = TextureCompression::fast }).getFormat() == MipFormat::rgba8,
          "a small image stays as it is");
  }

  void checkFiles()
  {
    const std::filesystem::path directory = std::filesystem::temp_directory_path() / "vke-blockCompression";
    std::filesystem::create_directories(directory);

    checkLoading(directory / "image.tga");

    std::filesystem::remove_all(directory);
  }

  // Of the color and of the alpha, in dB: how near what is decoded is to what it was made of
  void printQuality(const MipChain& chain,
                    const MipFormat format,
                    const vke::BlockQuality quality)
  {
    const uint32_t width = chain.getWidth();
    const uint32_t height = chain.getHeight();
    const uint32_t levels = chain.getLevelCount();
    const auto bytes = static_cast<size_t>(vke::mipTailBytes(width, height, levels, format));
    vke::StoredMips stored { .width = width, .height = height, .finestLevel = 0, .levelCount = levels, .format = format,
                             .texels = std::make_unique<unsigned char[]>(bytes) };
    unsigned char* const finest = stored.texels.get() + bytes - vke::mipLevelBytes(width, height, 0, format);
    double best = 1e9;

    for (int i = 0; i < 5; ++i)
    {
      const auto start = std::chrono::steady_clock::now();
      vke::compressRows(chain.getLevel(0), width, height, format, quality,
                        { .first = 0, .count = vke::texelBlock(format).count(height) }, finest);
      best = std::min(best, std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count());
    }

    const std::vector<unsigned char> decoded = decodeLevel(MipChain(std::move(stored)), 0);
    double color = 0.0;
    double alpha = 0.0;

    for (size_t i = 0; i < decoded.size(); ++i)
    {
      const double error = static_cast<double>(decoded[i]) - chain.getLevel(0)[i];

      (i % 4 == 3 ? alpha : color) += error * error;
    }

    const auto decibels = [](const double sum, const double samples) {
      return sum == 0.0 ? 99.0 : 10.0 * std::log10(255.0 * 255.0 * samples / sum);
    };
    const double texels = static_cast<double>(width) * height;

    std::cout << "  " << (format == MipFormat::bc1 ? "BC1" : "BC3")
              << (quality == vke::BlockQuality::high ? " high   " : " normal ") << best << " ms, "
              << texels / 1000.0 / best << " Mtexel/s, color " << decibels(color, texels * 3) << " dB, alpha "
              << decibels(alpha, texels) << " dB\n";
  }

  void measure(const std::span<char*> paths)
  {
    for (const char* path : paths)
    {
      const MipChain chain(vke::loadImageFile(path, 16384), MipEncoding::linear);
      std::cout << path << ": " << chain.getWidth() << " x " << chain.getHeight()
                << (chain.isOpaque() ? ", opaque\n" : ", with alpha\n");

      for (const MipFormat format : { MipFormat::bc1, MipFormat::bc3 })
      {
        printQuality(chain, format, vke::BlockQuality::normal);
        printQuality(chain, format, vke::BlockQuality::high);
      }
    }
  }

  void runChecks()
  {
    checkFormats();
    checkSizes();
    checkCopies();
    checkOpaque();
    checkSolidColors();
    checkGradients();
    checkCutout();
    checkOddSizes();
    checkWork();
    checkFiles();
  }

} // namespace

int main(const int argc,
         char** argv)
{
  try
  {
    if (argc > 2 && std::string_view(argv[1]) == "--time")
    {
      measure(std::span(argv, static_cast<size_t>(argc)).subspan(2));
      return 0;
    }

    runChecks();
    std::cout << g_checks << " checks, " << g_failures << " failures\n";

    return g_failures == 0 ? 0 : 1;
  }
  catch (const std::exception& e)
  {
    std::cout << "FAIL: " << e.what() << '\n';
    return 1;
  }
}
