#ifndef VKE_OBJECTLOADING_COMPRESSIONCHECK_H
#define VKE_OBJECTLOADING_COMPRESSIONCHECK_H

namespace vke {
  class VulkanEngine;
}

// Loads textures of an engine that compresses them, and changes, draws and drops them before and after they are. Returns
// whether each did what EngineConfig::Assets::textureCompression says. On a device without support for it, whether they
// stay as they are.
[[nodiscard]] bool checkCompression(vke::VulkanEngine& renderer);

#endif //VKE_OBJECTLOADING_COMPRESSIONCHECK_H
