#include "PhysicalDevice.h"
#include "DeviceRanking.h"
#include "RayRecursion.h"
#include "components/assets/textures/MipVulkanFormat.h"
#include "components/instance/Instance.h"
#include "components/window/Surface.h"
#include "utilities/MemoryTypes.h"
#include "utilities/TextureSlots.h"
#include <algorithm>
#include <array>
#include <stdexcept>
#include <string>
#include <string_view>

namespace vke {

  namespace {
    // The most storage buffers a pipeline layout gives one stage: a lit fragment shader has the object table and 7 of
    // the lighting set, and the ray tracing closest hit stage 5 of its own set and 3 of the lighting set. The spec
    // promises only 4.
    constexpr uint32_t storageBuffersPerStage = 8;

    template <typename Features>
    struct FeatureSpec {
      const char* name;
      vk::Bool32 Features::* member;
    };

    // The features the engine requires, tables shared by the suitability check and the device creation.
    constexpr std::array coreFeatures {
      FeatureSpec<vk::PhysicalDeviceFeatures>{ "geometryShader", &vk::PhysicalDeviceFeatures::geometryShader },
      FeatureSpec<vk::PhysicalDeviceFeatures>{ "fillModeNonSolid", &vk::PhysicalDeviceFeatures::fillModeNonSolid },
      FeatureSpec<vk::PhysicalDeviceFeatures>{ "samplerAnisotropy", &vk::PhysicalDeviceFeatures::samplerAnisotropy }
    };

    constexpr std::array vulkan12Features {
      FeatureSpec<vk::PhysicalDeviceVulkan12Features>{ "shaderSampledImageArrayNonUniformIndexing", &vk::PhysicalDeviceVulkan12Features::shaderSampledImageArrayNonUniformIndexing },
      FeatureSpec<vk::PhysicalDeviceVulkan12Features>{ "descriptorBindingPartiallyBound", &vk::PhysicalDeviceVulkan12Features::descriptorBindingPartiallyBound },
      FeatureSpec<vk::PhysicalDeviceVulkan12Features>{ "runtimeDescriptorArray", &vk::PhysicalDeviceVulkan12Features::runtimeDescriptorArray },
      FeatureSpec<vk::PhysicalDeviceVulkan12Features>{ "timelineSemaphore", &vk::PhysicalDeviceVulkan12Features::timelineSemaphore },
      // Vulkan 1.3 promises it, so asking for it leaves out no device
      FeatureSpec<vk::PhysicalDeviceVulkan12Features>{ "bufferDeviceAddress", &vk::PhysicalDeviceVulkan12Features::bufferDeviceAddress }
    };

    constexpr std::array vulkan13Features {
      FeatureSpec<vk::PhysicalDeviceVulkan13Features>{ "shaderDemoteToHelperInvocation", &vk::PhysicalDeviceVulkan13Features::shaderDemoteToHelperInvocation },
      FeatureSpec<vk::PhysicalDeviceVulkan13Features>{ "synchronization2", &vk::PhysicalDeviceVulkan13Features::synchronization2 },
      FeatureSpec<vk::PhysicalDeviceVulkan13Features>{ "dynamicRendering", &vk::PhysicalDeviceVulkan13Features::dynamicRendering }
    };

    // Needed only for ray tracing.
    constexpr std::array rayTracingVulkan12Features {
      FeatureSpec<vk::PhysicalDeviceVulkan12Features>{ "descriptorBindingVariableDescriptorCount", &vk::PhysicalDeviceVulkan12Features::descriptorBindingVariableDescriptorCount }
    };

    constexpr std::array accelerationStructureFeatures {
      FeatureSpec<vk::PhysicalDeviceAccelerationStructureFeaturesKHR>{ "accelerationStructure", &vk::PhysicalDeviceAccelerationStructureFeaturesKHR::accelerationStructure }
    };

    constexpr std::array rayTracingPipelineFeatures {
      FeatureSpec<vk::PhysicalDeviceRayTracingPipelineFeaturesKHR>{ "rayTracingPipeline", &vk::PhysicalDeviceRayTracingPipelineFeaturesKHR::rayTracingPipeline },
      // The cloud hit shader skips AABBs; the spec guarantees this where ray queries are supported too
      FeatureSpec<vk::PhysicalDeviceRayTracingPipelineFeaturesKHR>{ "rayTraversalPrimitiveCulling", &vk::PhysicalDeviceRayTracingPipelineFeaturesKHR::rayTraversalPrimitiveCulling }
    };

    // Shadow rays in the object hit shader are inline ray queries.
    constexpr std::array rayQueryFeatures {
      FeatureSpec<vk::PhysicalDeviceRayQueryFeaturesKHR>{ "rayQuery", &vk::PhysicalDeviceRayQueryFeaturesKHR::rayQuery }
    };

    // Empty when a stage can be given the storage buffers the raster pipelines need
    std::string findStorageBufferShortfall(const vk::PhysicalDeviceLimits& limits)
    {
      const uint32_t allowed = limits.maxPerStageDescriptorStorageBuffers;

      if (allowed >= storageBuffersPerStage)
      {
        return {};
      }

      return "allows " + std::to_string(allowed) + " storage buffers per shader stage, " +
             std::to_string(storageBuffersPerStage) + " are required";
    }

    vk::Format chooseBloomFormat(const vk::raii::PhysicalDevice& device)
    {
      constexpr vk::FormatFeatureFlags features = vk::FormatFeatureFlagBits::eColorAttachment
        | vk::FormatFeatureFlagBits::eColorAttachmentBlend | vk::FormatFeatureFlagBits::eSampledImage
        | vk::FormatFeatureFlagBits::eSampledImageFilterLinear;

      const vk::FormatProperties properties = device.getFormatProperties(vk::Format::eB10G11R11UfloatPack32);

      return (properties.optimalTilingFeatures & features) == features ? vk::Format::eB10G11R11UfloatPack32
                                                                       : vk::Format::eR16G16B16A16Sfloat;
    }

    constexpr std::array relaxedExtendedInstructionFeatures {
      FeatureSpec<vk::PhysicalDeviceShaderRelaxedExtendedInstructionFeaturesKHR>{ "shaderRelaxedExtendedInstruction", &vk::PhysicalDeviceShaderRelaxedExtendedInstructionFeaturesKHR::shaderRelaxedExtendedInstruction }
    };

    // Optional: lets the profiler reset its timestamp queries from the CPU. Without it GPU work is not timed.
    constexpr std::array hostQueryResetFeatures {
      FeatureSpec<vk::PhysicalDeviceVulkan12Features>{ "hostQueryReset", &vk::PhysicalDeviceVulkan12Features::hostQueryReset }
    };

    // Optional: lets textures be compressed. Without it they stay as they are.
    constexpr std::array textureCompressionFeatures {
      FeatureSpec<vk::PhysicalDeviceFeatures>{ "textureCompressionBC", &vk::PhysicalDeviceFeatures::textureCompressionBC }
    };

    template <typename Features, size_t N>
    const char* findMissingFeature(const std::array<FeatureSpec<Features>, N>& specs, const Features& supported)
    {
      for (const auto& spec : specs)
      {
        if (!(supported.*spec.member))
        {
          return spec.name;
        }
      }

      return nullptr;
    }

    vk::DeviceSize getDeviceLocalMemory(const vk::raii::PhysicalDevice& device)
    {
      const auto memoryProperties = device.getMemoryProperties();

      vk::DeviceSize total = 0;

      for (uint32_t i = 0; i < memoryProperties.memoryHeapCount; i++)
      {
        if (memoryProperties.memoryHeaps[i].flags & vk::MemoryHeapFlagBits::eDeviceLocal)
        {
          total += memoryProperties.memoryHeaps[i].size;
        }
      }

      return total;
    }

    template <typename Features, size_t N>
    void enableFeatures(const std::array<FeatureSpec<Features>, N>& specs, Features& features)
    {
      for (const auto& spec : specs)
      {
        features.*spec.member = vk::True;
      }
    }
  } // namespace

  PhysicalDevice::PhysicalDevice(const std::shared_ptr<Instance>& instance,
                                 std::shared_ptr<Surface> surface)
    : m_surface(std::move(surface))
  {
    pickPhysicalDevice(instance);

    m_queueFamilyIndices = findQueueFamilies(m_physicalDevice);

    updateSwapChainSupportDetails();
  }

  QueueFamilyIndices PhysicalDevice::getQueueFamilies() const
  {
    return m_queueFamilyIndices;
  }

  SwapChainSupportDetails PhysicalDevice::getSwapChainSupport() const
  {
    return m_swapChainSupportDetails;
  }

  vk::SampleCountFlags PhysicalDevice::getSupportedSampleCounts() const
  {
    const auto limits = m_physicalDevice.getProperties().limits;

    return limits.framebufferColorSampleCounts & limits.framebufferDepthSampleCounts;
  }

  uint32_t PhysicalDevice::findMemoryType(const uint32_t typeFilter,
                                          const vk::MemoryPropertyFlags& properties,
                                          const vk::MemoryPropertyFlags& preferred) const
  {
    const std::optional<uint32_t> type = findMemoryTypeIndex(m_physicalDevice.getMemoryProperties(), typeFilter,
                                                             properties, preferred);

    if (type)
    {
      return *type;
    }

    throw std::runtime_error("failed to find suitable memory type!");
  }

  vk::PhysicalDeviceMemoryProperties PhysicalDevice::getMemoryProperties() const
  {
    return m_physicalDevice.getMemoryProperties();
  }

  void PhysicalDevice::updateSwapChainSupportDetails()
  {
    m_swapChainSupportDetails = querySwapChainSupport(m_physicalDevice);
  }

  vk::FormatProperties PhysicalDevice::getFormatProperties(const vk::Format format) const
  {
    return m_physicalDevice.getFormatProperties(format);
  }

  vk::PhysicalDeviceProperties PhysicalDevice::getDeviceProperties() const
  {
    return m_physicalDevice.getProperties();
  }

  vk::raii::Device PhysicalDevice::createLogicalDevice(const vk::DeviceCreateInfo& deviceCreateInfo) const
  {
    return m_physicalDevice.createDevice(deviceCreateInfo);
  }

  vk::Format PhysicalDevice::findDepthFormat() const
  {
    return findSupportedFormat(
      {vk::Format::eD32Sfloat, vk::Format::eD32SfloatS8Uint, vk::Format::eD24UnormS8Uint},
      vk::ImageTiling::eOptimal,
      vk::FormatFeatureFlagBits::eDepthStencilAttachment
    );
  }

  vk::Format PhysicalDevice::getBloomFormat() const
  {
    return m_bloomFormat;
  }

  vk::Format PhysicalDevice::findSupportedFormat(const std::vector<vk::Format>& candidates,
                                               const vk::ImageTiling tiling,
                                               const vk::FormatFeatureFlags features) const
  {
    for (const auto& format : candidates)
    {
      const vk::FormatProperties formatProperties = getFormatProperties(format);

      if ((tiling == vk::ImageTiling::eLinear && (formatProperties.linearTilingFeatures & features) == features) ||
          (tiling == vk::ImageTiling::eOptimal && (formatProperties.optimalTilingFeatures & features) == features))
      {
        return format;
      }
    }

    throw std::runtime_error("failed to find supported format!");
  }

  bool PhysicalDevice::supportsRayTracing() const
  {
    return m_supportsRayTracing;
  }

  vk::PhysicalDeviceRayTracingPipelinePropertiesKHR PhysicalDevice::getRayTracingPipelineProperties() const
  {
    return m_physicalDevice.getProperties2<
      vk::PhysicalDeviceProperties2,
      vk::PhysicalDeviceRayTracingPipelinePropertiesKHR
    >().get<vk::PhysicalDeviceRayTracingPipelinePropertiesKHR>();
  }

  vk::DeviceSize PhysicalDevice::getMaxMemoryAllocationSize() const
  {
    return m_physicalDevice.getProperties2<
      vk::PhysicalDeviceProperties2,
      vk::PhysicalDeviceMaintenance3Properties
    >().get<vk::PhysicalDeviceMaintenance3Properties>().maxMemoryAllocationSize;
  }

  bool PhysicalDevice::supportsRelaxedExtendedInstruction() const
  {
    return m_supportsRelaxedExtendedInstruction;
  }

  bool PhysicalDevice::supportsHostQueryReset() const
  {
    return m_supportsHostQueryReset;
  }

  bool PhysicalDevice::supportsMemoryBudget() const
  {
    return m_supportsMemoryBudget;
  }

  bool PhysicalDevice::supportsTextureCompression() const
  {
    return m_supportsTextureCompression;
  }

  TimestampSupport PhysicalDevice::getTimestampSupport() const
  {
    const auto limits = m_physicalDevice.getProperties().limits;
    const auto queueFamilies = m_physicalDevice.getQueueFamilyProperties();

    const uint32_t validBits = std::min(queueFamilies[m_queueFamilyIndices.graphicsFamily.value()].timestampValidBits,
                                        queueFamilies[m_queueFamilyIndices.computeFamily.value()].timestampValidBits);

    return {
      .supported = m_supportsHostQueryReset && limits.timestampComputeAndGraphics && validBits > 0 &&
                   limits.timestampPeriod > 0.0f,
      .periodNanoseconds = static_cast<double>(limits.timestampPeriod),
      .validBits = validBits
    };
  }

  FrameStatistics::Memory PhysicalDevice::getMemoryUsage() const
  {
    FrameStatistics::Memory memory {
      .budgetAvailable = m_supportsMemoryBudget
    };

    const auto addHeaps = [&memory](const vk::PhysicalDeviceMemoryProperties& properties,
                                    const vk::PhysicalDeviceMemoryBudgetPropertiesEXT* budget) {
      for (uint32_t i = 0; i < properties.memoryHeapCount; i++)
      {
        const bool deviceLocal = static_cast<bool>(properties.memoryHeaps[i].flags & vk::MemoryHeapFlagBits::eDeviceLocal);
        const uint64_t usage = budget ? budget->heapUsage[i] : 0;
        const uint64_t limit = budget ? budget->heapBudget[i] : properties.memoryHeaps[i].size;

        (deviceLocal ? memory.deviceLocalUsageBytes : memory.hostUsageBytes) += usage;
        (deviceLocal ? memory.deviceLocalBudgetBytes : memory.hostBudgetBytes) += limit;
      }
    };

    if (m_supportsMemoryBudget)
    {
      const auto chain = m_physicalDevice.getMemoryProperties2<
        vk::PhysicalDeviceMemoryProperties2,
        vk::PhysicalDeviceMemoryBudgetPropertiesEXT
      >();

      addHeaps(chain.get<vk::PhysicalDeviceMemoryProperties2>().memoryProperties,
               &chain.get<vk::PhysicalDeviceMemoryBudgetPropertiesEXT>());
    }
    else
    {
      addHeaps(m_physicalDevice.getMemoryProperties(), nullptr);
    }

    return memory;
  }

  namespace {

    SamplerLimits getSamplerLimits(const vk::raii::PhysicalDevice& physicalDevice)
    {
      const auto limits = physicalDevice.getProperties().limits;

      return {
        .perStageSamplers = limits.maxPerStageDescriptorSamplers,
        .perStageSampledImages = limits.maxPerStageDescriptorSampledImages,
        .perSetSamplers = limits.maxDescriptorSetSamplers,
        .perSetSampledImages = limits.maxDescriptorSetSampledImages,
        .perStageResources = limits.maxPerStageResources
      };
    }

  } // namespace

  GpuCapabilities PhysicalDevice::getCapabilities() const
  {
    const auto properties = m_physicalDevice.getProperties();

    return {
      .deviceName = properties.deviceName,
      .deviceType = properties.deviceType,
      .apiVersion = properties.apiVersion,
      .rayTracing = m_supportsRayTracing,
      .textureCompression = m_supportsTextureCompression,
      .msaaSamples = m_msaaSamples,
      .depthFormat = findDepthFormat(),
      .maxShadowMaps = getMaxShadowMaps()
    };
  }

  uint32_t PhysicalDevice::getRayTracingTextureCapacity() const
  {
    // The layout and pool still exist without ray tracing; keep them minimal
    if (!m_supportsRayTracing)
    {
      return 1;
    }

    // The reserve covers the default maps
    return rayTracingTextureCapacity(getSamplerLimits(m_physicalDevice),
                                     countOf(getMaxShadowMaps()) - countOf(ShadowMapLimits{}));
  }

  ShadowMapLimits PhysicalDevice::getMaxShadowMaps() const
  {
    return maxShadowMapLimits(getSamplerLimits(m_physicalDevice));
  }

  PhysicalDevice::FeatureChain PhysicalDevice::makeEnabledFeatures(const bool rayTracing,
                                                                   const bool relaxedExtendedInstruction,
                                                                   const bool hostQueryReset,
                                                                   const bool textureCompression)
  {
    FeatureChain chain;

    enableFeatures(coreFeatures, chain.get<vk::PhysicalDeviceFeatures2>().features);

    if (textureCompression)
    {
      enableFeatures(textureCompressionFeatures, chain.get<vk::PhysicalDeviceFeatures2>().features);
    }

    enableFeatures(vulkan12Features, chain.get<vk::PhysicalDeviceVulkan12Features>());

    if (hostQueryReset)
    {
      enableFeatures(hostQueryResetFeatures, chain.get<vk::PhysicalDeviceVulkan12Features>());
    }
    enableFeatures(vulkan13Features, chain.get<vk::PhysicalDeviceVulkan13Features>());

    if (rayTracing)
    {
      enableFeatures(rayTracingVulkan12Features, chain.get<vk::PhysicalDeviceVulkan12Features>());
      enableFeatures(accelerationStructureFeatures, chain.get<vk::PhysicalDeviceAccelerationStructureFeaturesKHR>());
      enableFeatures(rayTracingPipelineFeatures, chain.get<vk::PhysicalDeviceRayTracingPipelineFeaturesKHR>());
      enableFeatures(rayQueryFeatures, chain.get<vk::PhysicalDeviceRayQueryFeaturesKHR>());
    }
    else
    {
      chain.unlink<vk::PhysicalDeviceAccelerationStructureFeaturesKHR>();
      chain.unlink<vk::PhysicalDeviceRayTracingPipelineFeaturesKHR>();
      chain.unlink<vk::PhysicalDeviceRayQueryFeaturesKHR>();
    }

    if (relaxedExtendedInstruction)
    {
      enableFeatures(relaxedExtendedInstructionFeatures, chain.get<vk::PhysicalDeviceShaderRelaxedExtendedInstructionFeaturesKHR>());
    }
    else
    {
      chain.unlink<vk::PhysicalDeviceShaderRelaxedExtendedInstructionFeaturesKHR>();
    }

    return chain;
  }

  void PhysicalDevice::pickPhysicalDevice(const std::shared_ptr<Instance>& instance)
  {
    struct Candidate {
      vk::raii::PhysicalDevice device;
      DeviceRank rank;
    };

    std::optional<Candidate> best;
    std::string rejections;

    for (const auto& device : instance->getPhysicalDevices())
    {
      const auto properties = device.getProperties();

      if (const auto reason = findRejectionReason(device))
      {
        rejections += "\n  " + std::string(properties.deviceName.data()) + ": " + *reason;
        continue;
      }

      const Candidate candidate {
        .device = device,
        .rank = {
          .type = properties.deviceType,
          .rayTracing = checkRayTracingSupport(device),
          .deviceLocalMemory = getDeviceLocalMemory(device)
        }
      };

      if (!best || isPreferredDevice(candidate.rank, best->rank))
      {
        best = candidate;
      }
    }

    if (!best)
    {
      throw std::runtime_error("failed to find a suitable GPU:" + rejections);
    }

    m_physicalDevice = best->device;
    m_supportsRayTracing = best->rank.rayTracing;
    m_supportsRelaxedExtendedInstruction = checkRelaxedExtendedInstructionSupport(best->device);
    m_supportsHostQueryReset = checkHostQueryResetSupport(best->device);
    const std::array memoryBudgetExtensions { memoryBudgetExtension };
    m_supportsMemoryBudget = findMissingExtension(best->device, memoryBudgetExtensions).empty();
    m_supportsTextureCompression = checkTextureCompressionSupport(best->device);
    m_msaaSamples = getMaxUsableSampleCount();
    m_bloomFormat = chooseBloomFormat(best->device);
  }

  std::optional<std::string> PhysicalDevice::findRejectionReason(const vk::raii::PhysicalDevice& device) const
  {
    const auto properties = device.getProperties();

    if (properties.apiVersion < vk::ApiVersion13)
    {
      // Built without std::format, which the Linux CI's standard library lacks.
      return "supports Vulkan " + std::to_string(vk::apiVersionMajor(properties.apiVersion)) + "." +
             std::to_string(vk::apiVersionMinor(properties.apiVersion)) + ", 1.3 is required";
    }

    if (!findQueueFamilies(device).isComplete())
    {
      return "no graphics, compute and present queue families";
    }

    if (const auto missing = findMissingExtension(device, deviceExtensions); !missing.empty())
    {
      return "missing extension " + missing;
    }

    const auto swapChainSupport = querySwapChainSupport(device);
    if (swapChainSupport.formats.empty() || swapChainSupport.presentModes.empty())
    {
      return "the surface offers no swapchain formats or present modes";
    }

    if (const auto shortfall = findStorageBufferShortfall(properties.limits); !shortfall.empty())
    {
      return shortfall;
    }

    const auto features = device.getFeatures2<
      vk::PhysicalDeviceFeatures2,
      vk::PhysicalDeviceVulkan12Features,
      vk::PhysicalDeviceVulkan13Features
    >();

    const char* missing = findMissingFeature(coreFeatures, features.get<vk::PhysicalDeviceFeatures2>().features);
    missing = missing ? missing : findMissingFeature(vulkan12Features, features.get<vk::PhysicalDeviceVulkan12Features>());
    missing = missing ? missing : findMissingFeature(vulkan13Features, features.get<vk::PhysicalDeviceVulkan13Features>());

    if (missing)
    {
      return std::string("missing feature ") + missing;
    }

    return std::nullopt;
  }

  QueueFamilyIndices PhysicalDevice::findQueueFamilies(const vk::raii::PhysicalDevice& device) const
  {
    QueueFamilyIndices indices;

    const auto queueFamilies = device.getQueueFamilyProperties();

    int i = 0;
    for (const auto& queueFamily : queueFamilies)
    {
      if (queueFamily.queueFlags & vk::QueueFlagBits::eGraphics)
      {
        indices.graphicsFamily = i;
      }

      if (queueFamily.queueFlags & vk::QueueFlagBits::eCompute)
      {
        indices.computeFamily = i;
      }

      if (device.getSurfaceSupportKHR(i, m_surface->getSurface()))
      {
        indices.presentFamily = i;
      }

      if (indices.isComplete())
      {
        break;
      }

      i++;
    }

    return indices;
  }

  std::string PhysicalDevice::findMissingExtension(const vk::raii::PhysicalDevice& device,
                                                   const std::span<const char* const> extensions)
  {
    const auto availableExtensions = device.enumerateDeviceExtensionProperties();

    for (const char* required : extensions)
    {
      const bool available = std::ranges::any_of(availableExtensions, [required](const auto& extension) {
        return std::string_view(extension.extensionName) == required;
      });

      if (!available)
      {
        return required;
      }
    }

    return {};
  }

  bool PhysicalDevice::checkRayTracingSupport(const vk::raii::PhysicalDevice& device)
  {
    if (!findMissingExtension(device, rayTracingDeviceExtensions).empty())
    {
      return false;
    }

    const auto rayTracingProperties = device.getProperties2<
      vk::PhysicalDeviceProperties2,
      vk::PhysicalDeviceRayTracingPipelinePropertiesKHR
    >().get<vk::PhysicalDeviceRayTracingPipelinePropertiesKHR>();

    if (!supportsRayRecursion(rayTracingProperties.maxRayRecursionDepth))
    {
      return false;
    }

    // The object hit shader runs its light loops in step across a subgroup (subgroupOr)
    const auto subgroupProperties = device.getProperties2<
      vk::PhysicalDeviceProperties2,
      vk::PhysicalDeviceSubgroupProperties
    >().get<vk::PhysicalDeviceSubgroupProperties>();

    if (!(subgroupProperties.supportedStages & vk::ShaderStageFlagBits::eClosestHitKHR) ||
        !(subgroupProperties.supportedOperations & vk::SubgroupFeatureFlagBits::eArithmetic))
    {
      return false;
    }

    const auto features = device.getFeatures2<
      vk::PhysicalDeviceFeatures2,
      vk::PhysicalDeviceVulkan12Features,
      vk::PhysicalDeviceAccelerationStructureFeaturesKHR,
      vk::PhysicalDeviceRayTracingPipelineFeaturesKHR,
      vk::PhysicalDeviceRayQueryFeaturesKHR
    >();

    return !findMissingFeature(rayTracingVulkan12Features, features.get<vk::PhysicalDeviceVulkan12Features>()) &&
           !findMissingFeature(accelerationStructureFeatures, features.get<vk::PhysicalDeviceAccelerationStructureFeaturesKHR>()) &&
           !findMissingFeature(rayTracingPipelineFeatures, features.get<vk::PhysicalDeviceRayTracingPipelineFeaturesKHR>()) &&
           !findMissingFeature(rayQueryFeatures, features.get<vk::PhysicalDeviceRayQueryFeaturesKHR>());
  }

  bool PhysicalDevice::checkRelaxedExtendedInstructionSupport(const vk::raii::PhysicalDevice& device)
  {
    const std::array extensions { relaxedExtendedInstructionExtension };

    if (!findMissingExtension(device, extensions).empty())
    {
      return false;
    }

    const auto features = device.getFeatures2<
      vk::PhysicalDeviceFeatures2,
      vk::PhysicalDeviceShaderRelaxedExtendedInstructionFeaturesKHR
    >();

    return !findMissingFeature(relaxedExtendedInstructionFeatures,
                               features.get<vk::PhysicalDeviceShaderRelaxedExtendedInstructionFeaturesKHR>());
  }

  bool PhysicalDevice::checkTextureCompressionSupport(const vk::raii::PhysicalDevice& device)
  {
    if (findMissingFeature(textureCompressionFeatures, device.getFeatures()))
    {
      return false;
    }

    static constexpr vk::FormatFeatureFlags needed = vk::FormatFeatureFlagBits::eSampledImage
      | vk::FormatFeatureFlagBits::eSampledImageFilterLinear | vk::FormatFeatureFlagBits::eTransferSrc
      | vk::FormatFeatureFlagBits::eTransferDst;

    // The feature promises all of this, so the check is defensive
    return std::ranges::all_of(std::array { MipFormat::bc1, MipFormat::bc3 }, [&device](const MipFormat format) {
      return std::ranges::all_of(std::array { MipEncoding::linear, MipEncoding::srgb },
                                 [&device, format](const MipEncoding encoding) {
        const vk::Format imageFormat = vulkanFormat(format, encoding);

        return (device.getFormatProperties(imageFormat).optimalTilingFeatures & needed) == needed;
      });
    });
  }

  bool PhysicalDevice::checkHostQueryResetSupport(const vk::raii::PhysicalDevice& device)
  {
    const auto features = device.getFeatures2<
      vk::PhysicalDeviceFeatures2,
      vk::PhysicalDeviceVulkan12Features
    >();

    return !findMissingFeature(hostQueryResetFeatures, features.get<vk::PhysicalDeviceVulkan12Features>());
  }

  SwapChainSupportDetails PhysicalDevice::querySwapChainSupport(const vk::raii::PhysicalDevice& device) const
  {
    const auto surface = m_surface->getSurface();

    return {
      .capabilities = device.getSurfaceCapabilitiesKHR(surface),
      .formats = device.getSurfaceFormatsKHR(surface),
      .presentModes = device.getSurfacePresentModesKHR(surface)
    };
  }

  vk::SampleCountFlagBits PhysicalDevice::getMaxUsableSampleCount() const
  {
    const vk::SampleCountFlags counts = getSupportedSampleCounts();

    constexpr std::array sampleCounts {
      vk::SampleCountFlagBits::e64,
      vk::SampleCountFlagBits::e32,
      vk::SampleCountFlagBits::e16,
      vk::SampleCountFlagBits::e8,
      vk::SampleCountFlagBits::e4,
      vk::SampleCountFlagBits::e2
    };

    for (const vk::SampleCountFlagBits count : sampleCounts)
    {
      if (counts & count)
      {
        return count;
      }
    }

    return vk::SampleCountFlagBits::e1;
  }

} // namespace vke