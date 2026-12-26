#ifndef VKE_BUFFERGROWTH_H
#define VKE_BUFFERGROWTH_H

#include <algorithm>
#include <bit>
#include <cstddef>

namespace vke {

  // The elements a buffer of capacity elements (0 when none is made) holds after it must hold count: the same when that
  // is enough, else the next power of two of count, and at least that of minimumCapacity
  [[nodiscard]] constexpr size_t grownCapacity(const size_t capacity,
                                               const size_t count,
                                               const size_t minimumCapacity)
  {
    return count <= capacity ? capacity : std::bit_ceil(std::max(count, minimumCapacity));
  }

} // namespace vke

#endif //VKE_BUFFERGROWTH_H
