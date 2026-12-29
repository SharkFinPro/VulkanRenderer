#ifndef VKE_MEMORYBUDGET_H
#define VKE_MEMORYBUDGET_H

#include <algorithm>
#include <cstdint>

// How much device-local memory the engine lets itself use, and how close it is to that. Plain arithmetic, so it is
// checked without a GPU (the memoryBudget headless test).

namespace vke {

  enum class MemoryPressure : uint8_t {
    // Room for more
    comfortable,
    // Within a tenth of the budget
    nearBudget,
    // Past it: the driver may page device memory out to system memory, or refuse the next allocation
    overBudget
  };

  [[nodiscard]] constexpr const char* memoryPressureName(const MemoryPressure pressure)
  {
    switch (pressure)
    {
      case MemoryPressure::comfortable: return "comfortable";
      case MemoryPressure::nearBudget: return "near budget";
      case MemoryPressure::overBudget: return "over budget";
    }

    return "unknown";
  }

  // The part of the driver's budget left alone, since that budget drops without notice when other processes allocate
  // and the driver's own allocations come out of it. It also covers a small mappable heap counted beside the main one.
  inline constexpr uint64_t s_memoryHeadroomDivisor = 16;

  // limitBytes is the driver's budget when it reports one (VK_EXT_memory_budget), else the size of the heaps, of which
  // three quarters are taken to be available. requestedBytes (0 for none) replaces what that gives, up to limitBytes.
  [[nodiscard]] constexpr uint64_t effectiveMemoryBudget(const bool driverReportsBudget,
                                                         const uint64_t limitBytes,
                                                         const uint64_t requestedBytes)
  {
    if (requestedBytes > 0)
    {
      return std::min(requestedBytes, limitBytes);
    }

    return limitBytes - (driverReportsBudget ? limitBytes / s_memoryHeadroomDivisor : limitBytes / 4);
  }

  [[nodiscard]] constexpr MemoryPressure memoryPressure(const uint64_t usageBytes,
                                                        const uint64_t budgetBytes)
  {
    if (usageBytes > budgetBytes)
    {
      return MemoryPressure::overBudget;
    }

    return usageBytes >= budgetBytes - budgetBytes / 10 ? MemoryPressure::nearBudget : MemoryPressure::comfortable;
  }

  // What is left of the budget
  [[nodiscard]] constexpr uint64_t memoryRoom(const uint64_t usageBytes,
                                              const uint64_t budgetBytes)
  {
    return budgetBytes - std::min(usageBytes, budgetBytes);
  }

} // namespace vke

#endif //VKE_MEMORYBUDGET_H
