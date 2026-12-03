#ifndef VKE_TEXTURE3DSIZE_H
#define VKE_TEXTURE3DSIZE_H

#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>

namespace vke {

  // Bytes of an RGBA8 volume, or nothing when a dimension is not positive or the total does not fit in size_t.
  // The product is formed in size_t, never in int.
  [[nodiscard]] constexpr std::optional<size_t> texture3DByteCount(const int width,
                                                                   const int height,
                                                                   const int depth)
  {
    if (width <= 0 || height <= 0 || depth <= 0)
    {
      return std::nullopt;
    }

    constexpr size_t max = std::numeric_limits<size_t>::max();
    constexpr size_t bytesPerTexel = 4;

    size_t total = bytesPerTexel;
    for (const auto dimension : { width, height, depth })
    {
      const auto extent = static_cast<size_t>(dimension);
      if (total > max / extent)
      {
        return std::nullopt;
      }

      total *= extent;
    }

    return total;
  }

} // namespace vke

#endif //VKE_TEXTURE3DSIZE_H
