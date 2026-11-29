#include "DeviceRanking.h"

namespace vke {

  int rankDeviceType(const vk::PhysicalDeviceType type)
  {
    switch (type)
    {
      case vk::PhysicalDeviceType::eDiscreteGpu:
        return 0;
      case vk::PhysicalDeviceType::eIntegratedGpu:
        return 1;
      case vk::PhysicalDeviceType::eVirtualGpu:
        return 2;
      case vk::PhysicalDeviceType::eCpu:
        return 4;
      default:
        return 3;
    }
  }

  bool isPreferredDevice(const DeviceRank& candidate,
                         const DeviceRank& current)
  {
    const int candidateType = rankDeviceType(candidate.type);
    const int currentType = rankDeviceType(current.type);

    if (candidateType != currentType)
    {
      return candidateType < currentType;
    }

    if (candidate.rayTracing != current.rayTracing)
    {
      return candidate.rayTracing;
    }

    return candidate.deviceLocalMemory > current.deviceLocalMemory;
  }

} // namespace vke
