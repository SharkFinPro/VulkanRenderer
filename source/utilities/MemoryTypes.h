#ifndef VKE_MEMORYTYPES_H
#define VKE_MEMORYTYPES_H

#include <vulkan/vulkan.hpp>
#include <cstdint>
#include <optional>

namespace vke {

  // Memory the CPU reads back: host cached when a coherent type of it is allowed, since reading uncached (write-combined)
  // memory is very slow
  inline constexpr vk::MemoryPropertyFlags s_readbackRequiredMemory =
    vk::MemoryPropertyFlagBits::eHostVisible | vk::MemoryPropertyFlagBits::eHostCoherent;
  inline constexpr vk::MemoryPropertyFlags s_readbackPreferredMemory = vk::MemoryPropertyFlagBits::eHostCached;

  // The first memory type of typeBits with the required and the preferred properties, else the first with the required
  // ones, else nullopt
  [[nodiscard]] inline std::optional<uint32_t> findMemoryTypeIndex(
    const vk::PhysicalDeviceMemoryProperties& memoryProperties,
    const uint32_t typeBits,
    const vk::MemoryPropertyFlags required,
    const vk::MemoryPropertyFlags preferred = {})
  {
    std::optional<uint32_t> fallback;

    for (uint32_t i = 0; i < memoryProperties.memoryTypeCount; ++i)
    {
      const vk::MemoryPropertyFlags flags = memoryProperties.memoryTypes[i].propertyFlags;

      if (!(typeBits & (1u << i)) || (flags & required) != required)
      {
        continue;
      }

      if ((flags & preferred) == preferred)
      {
        return i;
      }

      if (!fallback)
      {
        fallback = i;
      }
    }

    return fallback;
  }

} // namespace vke

#endif //VKE_MEMORYTYPES_H
