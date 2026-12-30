#ifndef VKE_RESIDENCYCHECK_H
#define VKE_RESIDENCYCHECK_H

#include <cstdint>

namespace vke {
  class VulkanEngine;
}

// A budget the engine is over whatever it holds, for the second of the checks
constexpr uint64_t s_hopelessBudgetBytes = 1024 * 1024;

// Lets the engine decide how many mip levels textures hold while memory has room, and overrides it in every way
// AssetManager has. Returns whether all of it did what the header says.
[[nodiscard]] bool checkResidency(vke::VulkanEngine& renderer);

// The same with a budget of s_hopelessBudgetBytes, where the engine takes all it may
[[nodiscard]] bool checkShortResidency(vke::VulkanEngine& renderer);

#endif //VKE_RESIDENCYCHECK_H
