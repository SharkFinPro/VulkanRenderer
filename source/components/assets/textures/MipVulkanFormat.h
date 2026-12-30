#ifndef VKE_MIPVULKANFORMAT_H
#define VKE_MIPVULKANFORMAT_H

#include "MipChain.h"
#include "MipFormat.h"
#include <vulkan/vulkan.hpp>

namespace vke {

  // The image format of a texture's levels: one that is decoded when sampled for sRGB colors, whatever they are stored in
  [[nodiscard]] constexpr vk::Format vulkanFormat(const MipFormat format,
                                                  const MipEncoding encoding)
  {
    const bool srgb = encoding == MipEncoding::srgb;

    switch (format)
    {
      case MipFormat::bc1:
        return srgb ? vk::Format::eBc1RgbSrgbBlock : vk::Format::eBc1RgbUnormBlock;
      case MipFormat::bc3:
        return srgb ? vk::Format::eBc3SrgbBlock : vk::Format::eBc3UnormBlock;
      default:
        return srgb ? vk::Format::eR8G8B8A8Srgb : vk::Format::eR8G8B8A8Unorm;
    }
  }

} // namespace vke

#endif //VKE_MIPVULKANFORMAT_H
