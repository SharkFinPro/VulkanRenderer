#ifndef VKE_HASH64_H
#define VKE_HASH64_H

#include <algorithm>
#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>

namespace vke {

  // The XXH64 hash: several gigabytes a second, for checksums and for names made from content. Not for anything an
  // attacker may choose. The result does not depend on how the bytes are split into updates, nor on the machine.
  // Checked by the derivedDataCache headless test.
  class Hash64 {
    // Before their first use: some compilers leave a constexpr member template undefined that is used above it

    template <typename T>
    [[nodiscard]] static constexpr T littleEndian(const T value)
    {
      if constexpr (std::endian::native == std::endian::little)
      {
        return value;
      }
      else
      {
        T swapped = 0;

        for (size_t i = 0; i < sizeof(T); ++i)
        {
          swapped = static_cast<T>((swapped << 8) | ((value >> (8 * i)) & 0xFF));
        }

        return swapped;
      }
    }

    template <typename T>
    [[nodiscard]] static T load(const unsigned char* bytes)
    {
      T value;
      std::memcpy(&value, bytes, sizeof(value));

      return littleEndian(value);
    }

  public:
    explicit Hash64(const uint64_t seed = 0)
      : m_seed(seed),
        m_lanes { seed + s_primes[0] + s_primes[1], seed + s_primes[1], seed, seed - s_primes[0] }
    {
    }

    Hash64& update(const void* data,
                   size_t size)
    {
      const auto* bytes = static_cast<const unsigned char*>(data);

      if (size == 0)
      {
        return *this;
      }

      m_size += size;

      if (m_buffered > 0)
      {
        const size_t taken = std::min(size, m_buffer.size() - m_buffered);
        std::memcpy(m_buffer.data() + m_buffered, bytes, taken);
        m_buffered += taken;
        bytes += taken;
        size -= taken;

        if (m_buffered < m_buffer.size())
        {
          return *this;
        }

        consume(m_buffer.data(), 1);
        m_buffered = 0;
      }

      consume(bytes, size / m_buffer.size());

      m_buffered = size % m_buffer.size();
      std::memcpy(m_buffer.data(), bytes + (size - m_buffered), m_buffered);

      return *this;
    }

    // Of a number's value, whatever the byte order
    Hash64& update(const uint64_t value)
    {
      const uint64_t stored = littleEndian(value);

      return update(&stored, sizeof(stored));
    }

    [[nodiscard]] uint64_t digest() const
    {
      uint64_t hash = m_seed + s_primes[4];

      if (m_size >= m_buffer.size())
      {
        hash = std::rotl(m_lanes[0], 1) + std::rotl(m_lanes[1], 7) + std::rotl(m_lanes[2], 12) +
               std::rotl(m_lanes[3], 18);

        for (const uint64_t lane : m_lanes)
        {
          hash = (hash ^ round(0, lane)) * s_primes[0] + s_primes[3];
        }
      }

      return avalanche(addTail(hash + m_size));
    }

  private:
    static constexpr std::array<uint64_t, 5> s_primes {
      0x9E3779B185EBCA87ull, 0xC2B2AE3D27D4EB4Full, 0x165667B19E3779F9ull, 0x85EBCA77C2B2AE63ull, 0x27D4EB2F165667C5ull
    };

    uint64_t m_seed;
    uint64_t m_size = 0;
    std::array<uint64_t, 4> m_lanes;

    // What does not fill a stripe yet
    std::array<unsigned char, 32> m_buffer {};
    size_t m_buffered = 0;

    [[nodiscard]] static uint64_t round(const uint64_t lane,
                                        const uint64_t input)
    {
      return std::rotl(lane + input * s_primes[1], 31) * s_primes[0];
    }

    void consume(const unsigned char* bytes,
                 const size_t stripes)
    {
      // Copied, so that the compiler can keep them in registers
      std::array<uint64_t, 4> lanes = m_lanes;

      for (size_t stripe = 0; stripe < stripes; ++stripe, bytes += 32)
      {
        lanes[0] = round(lanes[0], load<uint64_t>(bytes));
        lanes[1] = round(lanes[1], load<uint64_t>(bytes + 8));
        lanes[2] = round(lanes[2], load<uint64_t>(bytes + 16));
        lanes[3] = round(lanes[3], load<uint64_t>(bytes + 24));
      }

      m_lanes = lanes;
    }

    [[nodiscard]] uint64_t addTail(uint64_t hash) const
    {
      size_t at = 0;

      for (; at + 8 <= m_buffered; at += 8)
      {
        hash = std::rotl(hash ^ round(0, load<uint64_t>(m_buffer.data() + at)), 27) * s_primes[0] + s_primes[3];
      }

      if (at + 4 <= m_buffered)
      {
        hash = std::rotl(hash ^ (load<uint32_t>(m_buffer.data() + at) * s_primes[0]), 23) * s_primes[1] + s_primes[2];
        at += 4;
      }

      for (; at < m_buffered; ++at)
      {
        hash = std::rotl(hash ^ (m_buffer[at] * s_primes[4]), 11) * s_primes[0];
      }

      return hash;
    }

    [[nodiscard]] static uint64_t avalanche(uint64_t hash)
    {
      hash = (hash ^ (hash >> 33)) * s_primes[1];
      hash = (hash ^ (hash >> 29)) * s_primes[2];

      return hash ^ (hash >> 32);
    }
  };

  // The sixteen digits of a hash, for names
  [[nodiscard]] inline std::string toHexadecimal(const uint64_t hash)
  {
    constexpr const char* digits = "0123456789abcdef";
    std::string text(16, '0');

    for (size_t i = 0; i < text.size(); ++i)
    {
      text[i] = digits[(hash >> (60 - 4 * i)) & 0xF];
    }

    return text;
  }

} // namespace vke

#endif //VKE_HASH64_H
