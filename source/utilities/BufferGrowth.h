#ifndef VKE_BUFFERGROWTH_H
#define VKE_BUFFERGROWTH_H

#include <algorithm>
#include <bit>
#include <cstddef>
#include <stdexcept>
#include <string>

namespace vke {

  // The elements a buffer of capacity elements (0 when none is made) holds after it must hold count: the same when that
  // is enough, else the next power of two of count, and at least that of minimumCapacity
  [[nodiscard]] constexpr size_t grownCapacity(const size_t capacity,
                                               const size_t count,
                                               const size_t minimumCapacity)
  {
    return count <= capacity ? capacity : std::bit_ceil(std::max(count, minimumCapacity));
  }

  // A storage buffer bound whole must not pass maxRange, the device's maxStorageBufferRange; throws std::runtime_error,
  // naming what the buffer holds, when one of this many elements would
  inline void requireStorageRange(const size_t capacity,
                                  const size_t elementSize,
                                  const size_t maxRange,
                                  const char* what)
  {
    if (capacity > maxRange / elementSize)
    {
      throw std::runtime_error(std::string("The ") + what + " need a storage buffer of " +
                               std::to_string(capacity * elementSize) + " bytes, and the device binds at most " +
                               std::to_string(maxRange));
    }
  }

} // namespace vke

#endif //VKE_BUFFERGROWTH_H
