#ifndef VKE_PHYSICALDEVICE_H
#define VKE_PHYSICALDEVICE_H

#include "GpuCapabilities.h"
#include "components/profiler/FrameStatistics.h"
#include <vulkan/vulkan_raii.hpp>
#include <array>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace vke {

  class Instance;
  class Surface;

  #ifdef __APPLE__
  constexpr std::array<const char*, 3> deviceExtensions {
    vk::KHRSwapchainExtensionName,
    vk::KHRDynamicRenderingExtensionName,
    "VK_KHR_portability_subset"
  };
  #else
  constexpr std::array deviceExtensions {
    vk::KHRSwapchainExtensionName,
    vk::KHRDynamicRenderingExtensionName
  };
  #endif

  constexpr std::array rayTracingDeviceExtensions {
    vk::KHRRayTracingPipelineExtensionName,
    vk::KHRAccelerationStructureExtensionName,
    vk::KHRRayQueryExtensionName,
    vk::KHRBufferDeviceAddressExtensionName,
    vk::KHRDeferredHostOperationsExtensionName
  };

  // Optional: SPIR-V from shaders built with debug info can use OpExtInstWithForwardRefsKHR.
  constexpr const char* relaxedExtendedInstructionExtension = vk::KHRShaderRelaxedExtendedInstructionExtensionName;

  // Optional: per-heap usage and budget for FrameStatistics::memory.
  constexpr const char* memoryBudgetExtension = vk::EXTMemoryBudgetExtensionName;

  // Whether GPU work can be timed: timestamps on the graphics and compute queues, and host query reset.
  struct TimestampSupport {
    bool supported = false;
    double periodNanoseconds = 0.0;
    // The fewer of the graphics and compute queue families' valid bits.
    uint32_t validBits = 0;
  };

  struct QueueFamilyIndices {
    std::optional<uint32_t> graphicsFamily;
    std::optional<uint32_t> presentFamily;
    std::optional<uint32_t> computeFamily;

    [[nodiscard]] bool isComplete() const
    {
      return graphicsFamily.has_value() &&
             presentFamily.has_value() &&
             computeFamily.has_value();
    }
  };

  struct SwapChainSupportDetails {
    vk::SurfaceCapabilitiesKHR capabilities;
    std::vector<vk::SurfaceFormatKHR> formats;
    std::vector<vk::PresentModeKHR> presentModes;
  };

  class PhysicalDevice {
  public:
    PhysicalDevice(const std::shared_ptr<Instance>& instance,
                   std::shared_ptr<Surface> surface);

    [[nodiscard]] QueueFamilyIndices getQueueFamilies() const;

    [[nodiscard]] SwapChainSupportDetails getSwapChainSupport() const;

    // The sample counts both color and depth framebuffers can have
    [[nodiscard]] vk::SampleCountFlags getSupportedSampleCounts() const;

    // A type with the preferred properties as well when there is one (findMemoryTypeIndex); throws when no type has the
    // required ones
    [[nodiscard]] uint32_t findMemoryType(uint32_t typeFilter,
                                          const vk::MemoryPropertyFlags& properties,
                                          const vk::MemoryPropertyFlags& preferred = {}) const;

    [[nodiscard]] vk::PhysicalDeviceMemoryProperties getMemoryProperties() const;

    void updateSwapChainSupportDetails();

    [[nodiscard]] vk::FormatProperties getFormatProperties(vk::Format format) const;

    [[nodiscard]] vk::PhysicalDeviceProperties getDeviceProperties() const;

    [[nodiscard]] vk::raii::Device createLogicalDevice(const vk::DeviceCreateInfo& deviceCreateInfo) const;

    [[nodiscard]] vk::Format findDepthFormat() const;

    // The format of a view's bloom images, chosen once with the device: B10G11R11UfloatPack32 (4 bytes a texel) when it
    // can be rendered to, blended into and sampled with linear filtering, else R16G16B16A16Sfloat, which the spec
    // requires for all of that. The spec requires those features of B10G11R11 too, so the fallback is defensive.
    [[nodiscard]] vk::Format getBloomFormat() const;

    [[nodiscard]] vk::Format findSupportedFormat(const std::vector<vk::Format>& candidates,
                                                 vk::ImageTiling tiling,
                                                 vk::FormatFeatureFlags features) const;

    [[nodiscard]] bool supportsRayTracing() const;

    [[nodiscard]] vk::PhysicalDeviceRayTracingPipelinePropertiesKHR getRayTracingPipelineProperties() const;

    // The largest single VkDeviceMemory allocation the device allows (Vulkan 1.1 maintenance3)
    [[nodiscard]] vk::DeviceSize getMaxMemoryAllocationSize() const;

    [[nodiscard]] bool supportsRelaxedExtendedInstruction() const;

    [[nodiscard]] bool supportsHostQueryReset() const;

    [[nodiscard]] bool supportsMemoryBudget() const;

    // Whether 2D textures can be in the block compressed formats of MipVulkanFormat.h
    [[nodiscard]] bool supportsTextureCompression() const;

    [[nodiscard]] TimestampSupport getTimestampSupport() const;

    // Current usage and budget of the device-local and the other heaps; the rest of FrameStatistics::Memory is left for
    // LogicalDevice::updateMemoryUsage. Safe to call from any thread.
    [[nodiscard]] FrameStatistics::Memory getMemoryUsage() const;

    [[nodiscard]] GpuCapabilities getCapabilities() const;

    // Slots of the ray tracing texture array, from this device's descriptor limits (see rayTracingTextureCapacity).
    [[nodiscard]] uint32_t getRayTracingTextureCapacity() const;

    // The most shadow maps of each type this device can bind (see maxShadowMapLimits). The lighting set is sized by it.
    [[nodiscard]] ShadowMapLimits getMaxShadowMaps() const;

    // The features the engine enables; the suitability check tests exactly these.
    using FeatureChain = vk::StructureChain<
      vk::PhysicalDeviceFeatures2,
      vk::PhysicalDeviceVulkan12Features,
      vk::PhysicalDeviceVulkan13Features,
      vk::PhysicalDeviceAccelerationStructureFeaturesKHR,
      vk::PhysicalDeviceRayTracingPipelineFeaturesKHR,
      vk::PhysicalDeviceRayQueryFeaturesKHR,
      vk::PhysicalDeviceShaderRelaxedExtendedInstructionFeaturesKHR
    >;

    [[nodiscard]] static FeatureChain makeEnabledFeatures(bool rayTracing,
                                                          bool relaxedExtendedInstruction,
                                                          bool hostQueryReset,
                                                          bool textureCompression);

    friend class ImGuiInstance;

  private:
    vk::raii::PhysicalDevice m_physicalDevice = nullptr;

    std::shared_ptr<Surface> m_surface;

    vk::SampleCountFlagBits m_msaaSamples = vk::SampleCountFlagBits::e1;

    vk::Format m_bloomFormat = vk::Format::eR16G16B16A16Sfloat;

    QueueFamilyIndices m_queueFamilyIndices;

    SwapChainSupportDetails m_swapChainSupportDetails;

    bool m_supportsRayTracing = false;

    bool m_supportsRelaxedExtendedInstruction = false;

    bool m_supportsHostQueryReset = false;

    bool m_supportsMemoryBudget = false;

    bool m_supportsTextureCompression = false;

    void pickPhysicalDevice(const std::shared_ptr<Instance>& instance);

    // The first missing requirement, or nothing when the device is suitable.
    [[nodiscard]] std::optional<std::string> findRejectionReason(const vk::raii::PhysicalDevice& device) const;

    [[nodiscard]] QueueFamilyIndices findQueueFamilies(const vk::raii::PhysicalDevice& device) const;

    [[nodiscard]] static std::string findMissingExtension(const vk::raii::PhysicalDevice& device,
                                                          std::span<const char* const> extensions);

    [[nodiscard]] static bool checkRayTracingSupport(const vk::raii::PhysicalDevice& device);

    [[nodiscard]] static bool checkRelaxedExtendedInstructionSupport(const vk::raii::PhysicalDevice& device);

    [[nodiscard]] static bool checkHostQueryResetSupport(const vk::raii::PhysicalDevice& device);

    [[nodiscard]] static bool checkTextureCompressionSupport(const vk::raii::PhysicalDevice& device);

    [[nodiscard]] SwapChainSupportDetails querySwapChainSupport(const vk::raii::PhysicalDevice& device) const;

    [[nodiscard]] vk::SampleCountFlagBits getMaxUsableSampleCount() const;
  };

} // namespace vke

#endif //VKE_PHYSICALDEVICE_H
