#ifndef VKE_GPUCAPABILITIES_H
#define VKE_GPUCAPABILITIES_H

#include "components/lighting/lights/ShadowMapLimits.h"
#include <vulkan/vulkan.hpp>
#include <cstdint>
#include <string>

namespace vke {

  // What the selected GPU offers, for applications to adapt their UI or content to.
  struct GpuCapabilities {
    std::string deviceName;
    vk::PhysicalDeviceType deviceType = vk::PhysicalDeviceType::eOther;
    // The highest Vulkan version the device supports; the engine itself uses 1.3.
    uint32_t apiVersion = 0;
    // Ray tracing extensions and every feature the engine enables for them are available.
    bool rayTracing = false;
    // Whether textures can be compressed (EngineConfig::Assets::textureCompression): the BC formats. Without them they
    // stay as they are.
    bool textureCompression = false;
    vk::SampleCountFlagBits msaaSamples = vk::SampleCountFlagBits::e1;
    vk::Format depthFormat = vk::Format::eUndefined;
    // The highest shadow map limits LightingManager::setShadowMapLimits takes (memory may run out before them)
    ShadowMapLimits maxShadowMaps;
  };

} // namespace vke

#endif //VKE_GPUCAPABILITIES_H
