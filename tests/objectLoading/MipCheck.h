#ifndef VKE_MIPCHECK_H
#define VKE_MIPCHECK_H

#include <memory>
#include <vector>

namespace vke {
  class Texture2D;
  class VulkanEngine;
}

// Changes how many mip levels textures hold while everything that reads a texture draws them: a material, an ImGui
// window, a particle system and a volume surface's palette. Returns whether each request did what AssetManager says.
[[nodiscard]] bool checkMips(vke::VulkanEngine& renderer);

// Textures whose files are being read and whose levels are being uploaded, to destroy the engine meanwhile
[[nodiscard]] std::vector<std::shared_ptr<vke::Texture2D>> beginMipChanges(vke::VulkanEngine& renderer);

#endif //VKE_MIPCHECK_H
