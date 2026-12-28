#ifndef VKE_ALLOCATIONCHECK_H
#define VKE_ALLOCATIONCHECK_H

#include <memory>

namespace vke {
  class VulkanEngine;
}

// Creates far more resources than the device allows memory allocations, renders until they are uploaded, releases them
// and returns whether the engine's memory statistics stayed within bounds. Prints them as it goes.
[[nodiscard]] bool checkAllocations(vke::VulkanEngine& renderer);

#endif //VKE_ALLOCATIONCHECK_H
