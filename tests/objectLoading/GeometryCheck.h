#ifndef VKE_GEOMETRYCHECK_H
#define VKE_GEOMETRYCHECK_H

namespace vke {
  class VulkanEngine;
}

// Lets the engine decide which levels of detail models hold while memory has room, and overrides it in every way
// AssetManager has; also has a model's geometry read again. Returns whether all of it did what the headers say.
[[nodiscard]] bool checkGeometry(vke::VulkanEngine& renderer);

// The same with a budget of s_hopelessBudgetBytes, where the engine takes all it may
[[nodiscard]] bool checkShortGeometry(vke::VulkanEngine& renderer);

#endif //VKE_GEOMETRYCHECK_H
