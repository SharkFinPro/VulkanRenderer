#ifndef VKE_LITTLEENDIAN_H
#define VKE_LITTLEENDIAN_H

#include <bit>
#include <cstdint>
#include <span>

namespace vke {

  // Turns numbers around between their order in a cache entry, little endian, and the machine's
  inline void swapToLittleEndian(const std::span<uint32_t> values)
  {
    if constexpr (std::endian::native != std::endian::little)
    {
      for (uint32_t& value : values)
      {
        value = (value >> 24) | ((value >> 8) & 0xFF00u) | ((value << 8) & 0xFF0000u) | (value << 24);
      }
    }
  }

} // namespace vke

#endif //VKE_LITTLEENDIAN_H
