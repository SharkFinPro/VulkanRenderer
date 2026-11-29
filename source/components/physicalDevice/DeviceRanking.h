#ifndef VKE_DEVICERANKING_H
#define VKE_DEVICERANKING_H

#include <vulkan/vulkan.hpp>

namespace vke {

  // What GPU selection compares between devices that already meet every requirement.
  struct DeviceRank {
    vk::PhysicalDeviceType type = vk::PhysicalDeviceType::eOther;
    bool rayTracing = false;
    // The total size of the device-local memory heaps.
    vk::DeviceSize deviceLocalMemory = 0;
  };

  // Lower is better: discrete, integrated, virtual, other, then CPU (software) implementations.
  [[nodiscard]] int rankDeviceType(vk::PhysicalDeviceType type);

  // Whether candidate should replace current: a better device type, then ray tracing, then more device-local memory.
  // Ties keep current, so the first device enumerated wins.
  [[nodiscard]] bool isPreferredDevice(const DeviceRank& candidate,
                                       const DeviceRank& current);

} // namespace vke

#endif //VKE_DEVICERANKING_H
