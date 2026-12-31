// Blue noise by void and cluster (Ulichney 1993) on a torus, so the mask tiles. All the arithmetic after the Gaussian
// table is integer and the random numbers are made here, so a seed gives the same mask with every standard library.
#ifndef VKE_TESTS_BLUENOISE_GENERATOR_H
#define VKE_TESTS_BLUENOISE_GENERATOR_H

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <fstream>
#include <vector>

namespace blueNoise {

  inline constexpr int s_size = 64;
  inline constexpr int s_texels = s_size * s_size;
  inline constexpr int s_channels = 4;

  // SplitMix64
  class Random {
  public:
    explicit Random(const uint64_t seed) : m_state(seed) {}

    [[nodiscard]] uint32_t below(const uint32_t bound)
    {
      m_state += 0x9E3779B97F4A7C15ull;

      uint64_t x = m_state;
      x = (x ^ (x >> 30)) * 0xBF58476D1CE4E5B9ull;
      x = (x ^ (x >> 27)) * 0x94D049BB133111EBull;

      return static_cast<uint32_t>((x ^ (x >> 31)) % bound);
    }

  private:
    uint64_t m_state;
  };

  // A binary pattern and, at each texel, the sum of a Gaussian of sigma 1.5 around every set texel
  class Pattern {
  public:
    Pattern() : m_on(s_texels, false), m_energy(s_texels, 0)
    {
      for (int i = 0; i < s_texels; ++i)
      {
        const int x = std::min(i % s_size, s_size - i % s_size);
        const int y = std::min(i / s_size, s_size - i / s_size);
        const double gaussian = std::exp(-static_cast<double>(x * x + y * y) / (2.0 * 1.5 * 1.5));

        m_kernel.push_back(static_cast<int32_t>(std::lround(gaussian * (1 << 24))));
      }
    }

    void set(const int texel,
             const bool on)
    {
      m_on[texel] = on;

      for (int i = 0; i < s_texels; ++i)
      {
        const int x = (i % s_size - texel % s_size + s_size) % s_size;
        const int y = (i / s_size - texel / s_size + s_size) % s_size;

        m_energy[i] += on ? m_kernel[y * s_size + x] : -m_kernel[y * s_size + x];
      }
    }

    [[nodiscard]] bool isSet(const int texel) const { return m_on[texel]; }

    [[nodiscard]] int32_t energy(const int texel) const { return m_energy[texel]; }

    // The set texel with the most set texels around it
    [[nodiscard]] int tightestCluster() const
    {
      int found = -1;

      for (int i = 0; i < s_texels; ++i)
      {
        if (m_on[i] && (found < 0 || m_energy[i] > m_energy[found]))
        {
          found = i;
        }
      }

      return found;
    }

    // The clear texel with the fewest set texels around it
    [[nodiscard]] int largestVoid() const
    {
      int found = -1;

      for (int i = 0; i < s_texels; ++i)
      {
        if (!m_on[i] && (found < 0 || m_energy[i] < m_energy[found]))
        {
          found = i;
        }
      }

      return found;
    }

  private:
    std::vector<bool> m_on;
    std::vector<int32_t> m_energy;
    std::vector<int32_t> m_kernel;
  };

  inline constexpr int s_initialTexels = s_texels / 10;

  // Random set texels, moved from clusters to voids until none would gain
  [[nodiscard]] inline Pattern initialPattern(Random& random)
  {
    Pattern pattern;

    for (int count = 0; count < s_initialTexels;)
    {
      const int texel = static_cast<int>(random.below(s_texels));

      if (!pattern.isSet(texel))
      {
        pattern.set(texel, true);
        ++count;
      }
    }

    while (true)
    {
      const int cluster = pattern.tightestCluster();
      pattern.set(cluster, false);
      const int gap = pattern.largestVoid();

      if (pattern.energy(gap) == pattern.energy(cluster))
      {
        pattern.set(cluster, true);
        return pattern;
      }

      pattern.set(gap, true);
    }
  }

  // Every texel's place in the order, 0 to s_texels - 1
  [[nodiscard]] inline std::vector<int> rankMask(Random& random)
  {
    const Pattern prototype = initialPattern(random);
    std::vector<int> ranks(s_texels, 0);

    Pattern pattern = prototype;

    for (int rank = s_initialTexels - 1; rank >= 0; --rank)
    {
      const int cluster = pattern.tightestCluster();
      pattern.set(cluster, false);
      ranks[cluster] = rank;
    }

    pattern = prototype;

    // Past half, Ulichney ranks the tightest cluster of clear texels, which on a torus is this same largest void
    for (int rank = s_initialTexels; rank < s_texels; ++rank)
    {
      const int gap = pattern.largestVoid();
      pattern.set(gap, true);
      ranks[gap] = rank;
    }

    return ranks;
  }

  // RGBA texels, each channel a mask of its own that holds every value equally often
  [[nodiscard]] inline std::vector<uint8_t> generate(const uint64_t seed)
  {
    Random random(seed);
    std::vector<uint8_t> texels(static_cast<size_t>(s_texels) * s_channels);

    for (int channel = 0; channel < s_channels; ++channel)
    {
      const std::vector<int> ranks = rankMask(random);

      for (int i = 0; i < s_texels; ++i)
      {
        texels[static_cast<size_t>(i) * s_channels + channel] = static_cast<uint8_t>(ranks[i] * 256 / s_texels);
      }
    }

    return texels;
  }

  // The engine's 3D texture file: width, height and depth as little-endian int32, then the RGBA8 texels
  [[nodiscard]] inline bool writeTexture(const char* path,
                                         const std::vector<uint8_t>& texels)
  {
    constexpr std::array<char, 12> header { s_size, 0, 0, 0, s_size, 0, 0, 0, 1, 0, 0, 0 };
    std::ofstream file(path, std::ios::binary);

    file.write(header.data(), header.size());
    file.write(reinterpret_cast<const char*>(texels.data()), static_cast<std::streamsize>(texels.size()));
    file.close();

    return !file.fail();
  }

} // namespace blueNoise

#endif //VKE_TESTS_BLUENOISE_GENERATOR_H
