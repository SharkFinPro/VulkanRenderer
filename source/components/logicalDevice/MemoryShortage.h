#ifndef VKE_MEMORYSHORTAGE_H
#define VKE_MEMORYSHORTAGE_H

#include <cstdint>
#include <string>

namespace vke {

  // An allocation that failed for good and what the memory looked like then, for the error's message. Engine
  // independent: checked by the memoryBudget headless test.
  struct MemoryShortage {
    uint64_t requestBytes = 0;
    bool image = false;
    bool deviceLocal = true;
    uint64_t engineUsedBytes = 0;
    uint64_t engineReservedBytes = 0;
    uint32_t allocationCount = 0;
    uint32_t maxAllocationCount = 0;
    // Device-local memory in use and the effective budget it counts against
    uint64_t usageBytes = 0;
    uint64_t budgetBytes = 0;
  };

  [[nodiscard]] std::string describeMemoryShortage(const MemoryShortage& shortage);

} // namespace vke

#endif //VKE_MEMORYSHORTAGE_H
