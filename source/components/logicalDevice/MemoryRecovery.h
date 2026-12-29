#ifndef VKE_MEMORYRECOVERY_H
#define VKE_MEMORYRECOVERY_H

#include <cstdint>

namespace vke {

  // What LogicalDevice::allocateMemory does once the driver has refused an allocation
  enum class MemoryRecovery : uint8_t {
    // Gets memory back, which may wait for the frames already submitted, and tries again (MemoryReclaimer)
    reclaim,
    // Throws at once, with a message that does not describe the shortage: for a caller with something to fall back on
    none
  };

} // namespace vke

#endif //VKE_MEMORYRECOVERY_H
