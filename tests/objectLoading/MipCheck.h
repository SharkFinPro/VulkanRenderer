#ifndef VKE_MIPCHECK_H
#define VKE_MIPCHECK_H

namespace vke {
  class VulkanEngine;
}

// Changes how many mip levels textures hold while everything that reads a texture draws them: a material, an ImGui
// window, a particle system and a volume surface's palette. Returns whether each request did what AssetManager says.
[[nodiscard]] bool checkMips(vke::VulkanEngine& renderer);

#endif //VKE_MIPCHECK_H
