// Headless checks of MipChain, which makes a texture's mip levels on the CPU: sizes, both encodings, alpha weighing,
// odd and one texel wide images, the rules by which TextureStreamer changes them, and that s_mipChainVersion changes
// with what is made. No engine, no GPU: ctest runs this. mipChain --time S times the chain of an S x S image, and
// --time PATH the decoding of an image file and its chain.
#include "source/components/assets/textures/MipChain.h"
#include "source/components/assets/textures/MipStreaming.h"
#include "source/utilities/Hash64.h"
#include "source/utilities/JobPool.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <exception>
#include <iostream>
#include <memory>
#include <random>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace {

  using vke::MipEncoding;
  using Texel = std::array<int, 4>;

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

        for (size_t channel = 0; channel < 4; ++channel)
        {
          image.pixels.get()[(static_cast<size_t>(y) * width + x) * 4 + channel] =
            static_cast<unsigned char>(texel[channel]);
        }
      }
    }

    return image;
  }

  Texel texelOf(const vke::MipChain& chain,
                const uint32_t level,
                const uint32_t x,
                const uint32_t y)
  {
    const size_t width = vke::mipExtent(chain.getWidth(), level);
    const unsigned char* texel = chain.getLevel(level) + (y * width + x) * 4;

    return { texel[0], texel[1], texel[2], texel[3] };
  }

  bool isNear(const Texel& a,
              const Texel& b,
              const int tolerance)
  {
    return std::ranges::equal(a, b, [tolerance](const int x, const int y) { return std::abs(x - y) <= tolerance; });
  }

  double toLinear(const double stored)
  {
    return stored <= 0.04045 ? stored / 12.92 : std::pow((stored + 0.055) / 1.055, 2.4);
  }

  double toStored(const double linear)
  {
    return linear <= 0.0031308 ? linear * 12.92 : 1.055 * std::pow(linear, 1.0 / 2.4) - 0.055;
  }

  void checkSizes()
  {
    check(vke::mipLevelCount(1, 1) == 1 && vke::mipLevelCount(4096, 4096) == 13, "level counts of squares");
    check(vke::mipLevelCount(612, 2030) == 11 && vke::mipLevelCount(1, 5) == 3, "the longer side counts");
    check(vke::mipExtent(2030, 1) == 1015 && vke::mipExtent(2030, 2) == 507, "odd sizes round down");
    check(vke::mipExtent(3, 9) == 1 && vke::mipExtent(3, 40) == 1, "no side is under 1");

    check(vke::mipFloorCount(4096, 4096) == 7, "the floor starts at 64 x 64");
    check(vke::mipFloorCount(4096, 1) == 7, "by the longer side");
    check(vke::mipFloorCount(100, 100) == 6 && vke::mipFloorCount(612, 2030) == 6 && vke::mipFloorCount(65, 1) == 6,
          "no level of the floor has a side over 64");
    check(vke::mipFloorCount(129, 129) == 7, "which a level of 64 has not");
    check(vke::mipFloorCount(64, 8) == 7 && vke::mipFloorCount(32, 8) == 6 && vke::mipFloorCount(1, 1) == 1,
          "a small texture is all floor");

    check(vke::mipTailBytes(4, 4, 3) == (16 + 4 + 1) * 4, "bytes of a chain");
    check(vke::mipTailBytes(4, 4, 2) == (4 + 1) * 4 && vke::mipTailBytes(4, 4, 9) == 21 * 4, "bytes of its tail");
  }

  void checkLinearMeans()
  {
    const vke::MipChain chain(makeImage(4, 2, [](const uint32_t x, const uint32_t y) {
      return Texel { static_cast<int>(x * 10), static_cast<int>(y * 100), x < 2 ? 255 : 0, 255 };
    }), MipEncoding::linear);

    check(chain.getLevelCount() == 3, "4 x 2 has three levels");
    check(texelOf(chain, 1, 0, 0) == Texel { 5, 50, 255, 255 }, "the mean of the first four texels");
    check(texelOf(chain, 1, 1, 0) == Texel { 25, 50, 0, 255 }, "the mean of the last four texels");
    check(texelOf(chain, 2, 0, 0) == Texel { 15, 50, 128, 255 }, "a 2 x 1 level averages two texels");
  }

  void checkSrgbMeans()
  {
    const auto checker = [](const uint32_t x, const uint32_t y) {
      const int value = (x + y) % 2 == 0 ? 255 : 0;
      return Texel { value, value, value, 255 };
    };

    const vke::MipChain srgb(makeImage(8, 8, checker), MipEncoding::srgb);
    const vke::MipChain linear(makeImage(8, 8, checker), MipEncoding::linear);

    check(texelOf(srgb, 1, 2, 2) == Texel { 188, 188, 188, 255 }, "sRGB black and white average to half the light");
    check(texelOf(linear, 1, 2, 2) == Texel { 128, 128, 128, 255 }, "linear ones to half the value");
    check(texelOf(srgb, 3, 0, 0) == Texel { 188, 188, 188, 255 }, "and stay there down to 1 x 1");

    bool kept = true;

    for (int value = 0; value < 256; ++value)
    {
      const vke::MipChain flat(makeImage(2, 2, [value](uint32_t, uint32_t) {
        return Texel { value, value, value, value };
      }), MipEncoding::srgb);

      kept = kept && texelOf(flat, 1, 0, 0) == Texel { value, value, value, value };
    }

    check(kept, "a flat sRGB image keeps its color and alpha");

    const vke::MipChain alpha(makeImage(2, 1, [](const uint32_t x, uint32_t) {
      return Texel { 90, 90, 90, x == 0 ? 0 : 200 };
    }), MipEncoding::srgb);

    check(texelOf(alpha, 1, 0, 0) == Texel { 90, 90, 90, 100 }, "alpha is averaged as stored in an sRGB image");
  }

  void checkAlpha()
  {
    const auto cutout = [](const uint32_t x, uint32_t) {
      return x == 0 ? Texel { 0, 200, 0, 255 } : Texel { 255, 0, 255, 0 };
    };

    const vke::MipChain chain(makeImage(2, 2, cutout), MipEncoding::linear);

    check(texelOf(chain, 1, 0, 0) == Texel { 0, 200, 0, 128 }, "what clear texels hide does not show, coverage averages");

    const vke::MipChain clear(makeImage(4, 2, [](const uint32_t x, uint32_t) {
      return x < 2 ? Texel { static_cast<int>(x) * 100, 40, 0, 0 } : Texel { 9, 9, 9, 255 };
    }), MipEncoding::linear);

    check(texelOf(clear, 1, 0, 0) == Texel { 50, 40, 0, 0 }, "clear texels alone keep their plain mean");

    const vke::MipChain flat(makeImage(2, 1, [](const uint32_t x, uint32_t) {
      return Texel { static_cast<int>(x) * 100, 0, 0, 0 };
    }), MipEncoding::linear);

    check(texelOf(flat, 1, 0, 0) == Texel { 50, 0, 0, 0 }, "nor does an alpha of 0 everywhere lose the colors");

    const vke::MipChain data(makeImage(2, 2, cutout), MipEncoding::data);

    check(texelOf(data, 1, 0, 0) == Texel { 128, 100, 128, 128 }, "data is averaged whatever its alpha holds");
  }

  void checkOddSizes()
  {
    const vke::MipChain five(makeImage(5, 1, [](const uint32_t x, uint32_t) {
      return Texel { static_cast<int>(x) * 50, x == 2 ? 250 : 0, 0, 255 };
    }), MipEncoding::linear);

    // Two parts of two and a half texels: 0, 1 and half of 2, then the other half, 3 and 4
    check(five.getLevelCount() == 3, "5 x 1 has three levels");
    check(texelOf(five, 1, 0, 0) == Texel { 40, 50, 0, 255 }, "the first part of an odd row");
    check(texelOf(five, 1, 1, 0) == Texel { 160, 50, 0, 255 }, "the second part of an odd row");
    check(texelOf(five, 2, 0, 0) == Texel { 100, 50, 0, 255 }, "the mean survives");

    const vke::MipChain column(makeImage(1, 3, [](uint32_t, const uint32_t y) {
      return Texel { static_cast<int>(y) * 90, 30, 60, 255 };
    }), MipEncoding::linear);

    check(column.getLevelCount() == 2 && texelOf(column, 1, 0, 0) == Texel { 90, 30, 60, 255 }, "a 1 x 3 column");

    const vke::MipChain dot(makeImage(1, 1, [](uint32_t, uint32_t) { return Texel { 1, 2, 3, 4 }; }),
                            MipEncoding::linear);

    check(dot.getLevelCount() == 1 && texelOf(dot, 0, 0, 0) == Texel { 1, 2, 3, 4 }, "1 x 1 is its only level");
  }

  // The mean over the area under a texel, computed the slow way
  Texel referenceTexel(const vke::MipChain& chain,
                       const uint32_t level,
                       const uint32_t x,
                       const uint32_t y,
                       const MipEncoding encoding)
  {
    const uint32_t width = vke::mipExtent(chain.getWidth(), level - 1);
    const uint32_t height = vke::mipExtent(chain.getHeight(), level - 1);
    const double scaleX = static_cast<double>(width) / vke::mipExtent(chain.getWidth(), level);
    const double scaleY = static_cast<double>(height) / vke::mipExtent(chain.getHeight(), level);
    const bool srgb = encoding == MipEncoding::srgb;

    const auto overlap = [](const double start, const double size, const uint32_t texel) {
      return std::max(std::min(start + size, texel + 1.0) - std::max(start, static_cast<double>(texel)), 0.0);
    };

    std::array<double, 4> sum {};
    double alphaSum = 0.0;
    double weightSum = 0.0;

    for (uint32_t sourceY = 0; sourceY < height; ++sourceY)
    {
      for (uint32_t sourceX = 0; sourceX < width; ++sourceX)
      {
        const double weight = overlap(x * scaleX, scaleX, sourceX) * overlap(y * scaleY, scaleY, sourceY);
        const Texel texel = texelOf(chain, level - 1, sourceX, sourceY);
        const double alpha = texel[3] / 255.0;

        for (size_t channel = 0; channel < 3; ++channel)
        {
          const double stored = texel[channel] / 255.0;
          sum[channel] += weight * alpha * (srgb ? toLinear(stored) : stored);
        }

        alphaSum += weight * alpha;
        weightSum += weight;
      }
    }

    Texel result { 0, 0, 0, static_cast<int>(alphaSum / weightSum * 255.0 + 0.5) };

    for (size_t channel = 0; channel < 3; ++channel)
    {
      const double mean = sum[channel] / alphaSum;
      result[channel] = static_cast<int>((srgb ? toStored(mean) : mean) * 255.0 + 0.5);
    }

    return result;
  }

  bool matchesReference(const vke::MipChain& chain,
                        const MipEncoding encoding)
  {
    for (uint32_t level = 1; level < chain.getLevelCount(); ++level)
    {
      for (uint32_t y = 0; y < vke::mipExtent(chain.getHeight(), level); ++y)
      {
        for (uint32_t x = 0; x < vke::mipExtent(chain.getWidth(), level); ++x)
        {
          if (!isNear(texelOf(chain, level, x, y), referenceTexel(chain, level, x, y, encoding), 1))
          {
            return false;
          }
        }
      }
    }

    return true;
  }

  void checkAgainstReference()
  {
    constexpr std::array<std::pair<uint32_t, uint32_t>, 6> sizes {{
      { 16, 16 }, { 17, 9 }, { 31, 1 }, { 1, 22 }, { 12, 7 }, { 13, 24 }
    }};

    std::mt19937 random(7);
    bool matches = true;

    for (const auto& [width, height] : sizes)
    {
      for (const bool opaque : { true, false })
      {
        for (const MipEncoding encoding : { MipEncoding::linear, MipEncoding::srgb })
        {
          const vke::MipChain chain(makeImage(width, height, [&random, opaque](uint32_t, uint32_t) {
            const auto value = [&random] { return static_cast<int>(random() % 256); };
            // Alpha of at least 1, so that every mean has a color
            return Texel { value(), value(), value(), opaque ? 255 : std::max(value(), 1) };
          }), encoding);

          matches = matches && matchesReference(chain, encoding);
        }
      }
    }

    check(matches, "random images of all shapes match an area average within rounding");
  }

  void checkSource()
  {
    bool threw = false;

    try
    {
      static_cast<void>(vke::loadMipChain({ .path = "no such image.png" }, 4096, MipEncoding::linear));
    }
    catch (const std::runtime_error&)
    {
      threw = true;
    }

    check(threw, "a source that is gone throws");

    const vke::CancellationToken token;
    token.cancel();
    check(vke::loadMipChain({ .path = "no such image.png" }, 4096, MipEncoding::linear, { .cancellation = &token })
            .empty(), "a cancelled source is not even read");
    check(vke::MipChain(makeImage(4, 4, [](uint32_t, uint32_t) { return Texel {}; }), MipEncoding::linear,
                        { .cancellation = &token }).empty(), "nor are a cancelled image's levels made");
    check(vke::MipChain {}.empty(), "a chain of nothing is empty");
  }

  bool sameTexels(const vke::MipChain& a,
                  const vke::MipChain& b)
  {
    bool same = a.getLevelCount() == b.getLevelCount();

    for (uint32_t level = 0; same && level < a.getLevelCount(); ++level)
    {
      const size_t bytes = static_cast<size_t>(vke::mipExtent(a.getWidth(), level)) *
                           vke::mipExtent(a.getHeight(), level) * 4;

      same = std::equal(a.getLevel(level), a.getLevel(level) + bytes, b.getLevel(level));
    }

    return same;
  }

  // Large enough that the first levels are split
  void checkSharedWork()
  {
    vke::JobPool pool(3);
    bool same = true;

    for (const auto& [width, height] : { std::pair { 1024u, 768u }, std::pair { 1023u, 1025u } })
    {
      for (const bool opaque : { true, false })
      {
        const auto texelAt = [opaque](const uint32_t x, const uint32_t y) {
          return Texel { static_cast<int>((x * y) & 255), static_cast<int>((x ^ y) & 255), static_cast<int>(y & 255),
                         opaque ? 255 : static_cast<int>((x + y) & 255) };
        };

        same = same && sameTexels(vke::MipChain(makeImage(width, height, texelAt), MipEncoding::linear),
                                  vke::MipChain(makeImage(width, height, texelAt), MipEncoding::linear,
                                                { .pool = &pool }));
      }
    }

    check(same, "threads that share the work make the same levels");
  }

  void checkRetargeting()
  {
    check(vke::isOnTheWay(5, 8, 8) && vke::isOnTheWay(5, 7, 9), "an image on the way to more levels is finished");
    check(!vke::isOnTheWay(5, 9, 7), "one past what is asked for is not");
    check(vke::isOnTheWay(9, 6, 5) && !vke::isOnTheWay(9, 5, 6), "the same for fewer levels");

    // Asked for in every step of an image that takes ten, in an order that keeps changing
    uint32_t underWay = 0;
    uint32_t steps = 0;

    for (uint32_t i = 0; i < 1000 && steps < 10; ++i)
    {
      const uint32_t target = 6 + i * 7 % 5;
      const bool keep = underWay != 0 && vke::isOnTheWay(5, underWay, target);

      underWay = keep ? underWay : target;
      steps = keep ? steps + 1 : 0;
    }

    check(steps == 10, "requests that keep changing let an image be finished");
  }

  void checkByteShares()
  {
    check(vke::fitsBeside(0, 100, 10), "what is larger than the limit goes alone");
    check(!vke::fitsBeside(1, 10, 10) && vke::fitsBeside(1, 9, 10) && !vke::fitsBeside(20, 0, 10),
          "and else only what is left of it");

    const auto total = std::make_shared<vke::ByteShare::Total>(0);

    {
      vke::ByteShare first(total, 10);
      vke::ByteShare second(total, 5);
      check(*total == 15, "shares add up");

      vke::ByteShare moved(std::move(first));
      check(*total == 15, "moving one changes nothing");

      second = vke::ByteShare(total, 7);
      check(*total == 17, "replacing one gives its bytes back");

      second.shrink(8);
      check(*total == 17, "a share does not grow");
      second.shrink(3);
      check(*total == 13, "but gives back what it does not need");
    }

    check(*total == 0, "all are given back");
  }

  // Of all levels, the finest first
  uint64_t hashOf(const vke::MipChain& chain)
  {
    vke::Hash64 hash;

    for (uint32_t level = 0; level < chain.getLevelCount(); ++level)
    {
      hash.update(chain.getLevel(level),
                  static_cast<size_t>(vke::mipLevelBytes(chain.getWidth(), chain.getHeight(), level)));
    }

    return hash.digest();
  }

  // What the levels were when s_mipChainVersion was last changed. Only what is made of integers alone, which every
  // compiler does alike: square powers of two, no alpha, no sRGB.
  void checkVersion()
  {
    constexpr const char* advice =
      "the levels of an image are other ones than before. If that is meant, increase s_mipChainVersion (MipChain.h) and "
      "update the hash here: else the derived data cache on users' disks goes on giving them the old levels";

    static_assert(vke::s_mipChainVersion == 1, "A new version: check that the hashes here are of what it makes");

    const vke::MipChain made(makeImage(128, 128, [](const uint32_t x, const uint32_t y) {
      const uint32_t mixed = (x * 2654435761u) ^ (y * 2246822519u);

      return Texel { static_cast<int>(mixed >> 24), static_cast<int>((mixed >> 16) & 255), static_cast<int>(x), 255 };
    }), MipEncoding::linear);
    check(hashOf(made) == 0xd8597fc72628abfb, advice);

    const vke::MipChain decoded(vke::loadImageFile(VKE_CHECKER_IMAGE, 4096), MipEncoding::linear);
    check(hashOf(decoded) == 0x1d62842df4f13aa3, advice);
  }

  double millisecondsSince(const std::chrono::steady_clock::time_point start)
  {
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
  }

  void timeChain(const char* name,
                 const uint32_t size,
                 const MipEncoding encoding,
                 const int alphaMask,
                 vke::JobPool* pool)
  {
    double best = 1e9;

    for (int run = 0; run < 5; ++run)
    {
      auto image = makeImage(size, size, [alphaMask](const uint32_t x, const uint32_t y) {
        return Texel { static_cast<int>(x & 255), static_cast<int>(y & 255), static_cast<int>((x ^ y) & 255),
                       255 - (static_cast<int>(x) & alphaMask) };
      });

      const auto start = std::chrono::steady_clock::now();
      const vke::MipChain chain(std::move(image), encoding, { .pool = pool });
      best = std::min(best, millisecondsSince(start));
    }

    std::cout << name << ' ' << size << ": " << best << " ms\n";
  }

  void timeFile(const std::string& path)
  {
    auto start = std::chrono::steady_clock::now();
    vke::ImageFile image = vke::loadImageFile(path, 16384);
    const double decode = millisecondsSince(start);

    start = std::chrono::steady_clock::now();
    const vke::MipChain chain(std::move(image), MipEncoding::linear);

    std::cout << chain.getWidth() << " x " << chain.getHeight() << ": decode " << decode << " ms, mips "
              << millisecondsSince(start) << " ms\n";
  }

  int time(const std::string_view argument)
  {
    uint32_t size = 0;
    const auto result = std::from_chars(argument.data(), argument.data() + argument.size(), size);

    if (result.ec != std::errc() || size == 0 || size > 16384)
    {
      timeFile(std::string(argument));
      return 0;
    }

    vke::JobPool pool;

    for (vke::JobPool* shared : { static_cast<vke::JobPool*>(nullptr), &pool })
    {
      std::cout << (shared != nullptr ? "shared with a job pool" : "on one thread") << '\n';
      timeChain("linear, opaque", size, MipEncoding::linear, 0, shared);
      timeChain("linear, weighed by alpha", size, MipEncoding::linear, 255, shared);
      timeChain("sRGB, opaque", size, MipEncoding::srgb, 0, shared);
    }

    return 0;
  }

  int runChecks()
  {
    checkSizes();
    checkLinearMeans();
    checkSrgbMeans();
    checkAlpha();
    checkOddSizes();
    checkAgainstReference();
    checkSource();
    checkSharedWork();
    checkRetargeting();
    checkByteShares();
    checkVersion();

    std::cout << g_checks << " checks, " << g_failures << " failures\n";

    return g_failures == 0 ? 0 : 1;
  }

} // namespace

int main(const int argc,
         char** argv)
{
  try
  {
    return argc == 3 && std::string_view(argv[1]) == "--time" ? time(argv[2]) : runChecks();
  }
  catch (const std::exception& e)
  {
    std::cout << "FAIL: " << e.what() << '\n';
    return 1;
  }
}
