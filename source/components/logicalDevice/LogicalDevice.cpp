#include "LogicalDevice.h"
#include "DeferredDestructionQueue.h"
#include "components/logicalDevice/DeviceObject.h"
#include "components/instance/Instance.h"
#include "components/physicalDevice/PhysicalDevice.h"
#include <algorithm>
#include <array>
#include <bit>
#include <cassert>
#include <iterator>
#include <set>
#include <string>

namespace vke {

  LogicalDevice::LogicalDevice(const std::shared_ptr<PhysicalDevice>& physicalDevice,
                               const bool debugUtilsEnabled)
    : m_physicalDevice(physicalDevice), m_debugUtilsEnabled(debugUtilsEnabled)
  {
    createDevice();

    m_retiredResources = std::make_unique<DeferredDestructionQueue>();
  }

  LogicalDevice::~LogicalDevice()
  {
    shutdown();
  }

  void LogicalDevice::shutdown()
  {
    if (m_shutDown)
    {
      return;
    }

    m_device.waitIdle();

    // What was retired may hold objects that are shut down next, or be held by them
    m_retiredResources->destroyAll();

    shutdownObjects();

    m_retiredResources->destroyAll();

    trimPool();

    m_shutDown = true;

    m_graphicsQueue = nullptr;
    m_presentQueue = nullptr;
    m_computeQueue = nullptr;
    m_device = nullptr;
  }

  bool LogicalDevice::isShutDown() const
  {
    return m_shutDown;
  }

  void LogicalDevice::shutdownObjects()
  {
    // Shutting an object down unregisters it, and may destroy other objects, which unregister themselves.
    m_objects.shutdownNewestFirst([](DeviceObject& object) {
      object.shutdown();
    });
  }

  uint64_t LogicalDevice::registerObject(DeviceObject* object,
                                         const ResourceKind kind)
  {
    const uint64_t id = m_objects.add(object);

    m_residentCounts[static_cast<size_t>(kind)].fetch_add(1, std::memory_order_relaxed);

    return id;
  }

  void LogicalDevice::unregisterObject(const uint64_t id,
                                       const ResourceKind kind)
  {
    // Only once per object, whether it unregisters itself or the registry dropped it
    if (m_objects.remove(id))
    {
      m_residentCounts[static_cast<size_t>(kind)].fetch_sub(1, std::memory_order_relaxed);
    }
  }

  uint32_t LogicalDevice::getResidentCount(const ResourceKind kind) const
  {
    return m_residentCounts[static_cast<size_t>(kind)].load(std::memory_order_relaxed);
  }

  vk::raii::QueryPool LogicalDevice::createQueryPool(const vk::QueryPoolCreateInfo& queryPoolCreateInfo) const
  {
    return m_device.createQueryPool(queryPoolCreateInfo);
  }

  bool LogicalDevice::getQueryPoolResults(const vk::QueryPool queryPool,
                                          const uint32_t firstQuery,
                                          const uint32_t queryCount,
                                          const std::span<uint64_t> resultsWithAvailability) const
  {
    if (queryCount == 0 || resultsWithAvailability.size() < static_cast<size_t>(queryCount) * 2)
    {
      return false;
    }

    // The raw call: the vulkan-hpp wrappers return a new vector each time, and this runs every frame
    const VkResult result = m_device.getDispatcher()->vkGetQueryPoolResults(
      *m_device,
      static_cast<VkQueryPool>(queryPool),
      firstQuery,
      queryCount,
      static_cast<size_t>(queryCount) * 2 * sizeof(uint64_t),
      resultsWithAvailability.data(),
      2 * sizeof(uint64_t),
      VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WITH_AVAILABILITY_BIT
    );

    return result == VK_SUCCESS || result == VK_NOT_READY;
  }

  std::shared_ptr<PhysicalDevice> LogicalDevice::getPhysicalDevice() const
  {
    return m_physicalDevice;
  }

  void LogicalDevice::waitIdle() const
  {
    m_device.waitIdle();
  }

  bool LogicalDevice::debugUtilsEnabled() const
  {
    return m_debugUtilsEnabled;
  }

  void LogicalDevice::setObjectName(const vk::ObjectType objectType,
                                    const uint64_t handle,
                                    const std::string_view name) const
  {
    if (!m_debugUtilsEnabled || !*m_device || name.empty())
    {
      return;
    }

    // A copy, for the null terminator
    const std::string nameCopy(name);

    const vk::DebugUtilsObjectNameInfoEXT nameInfo {
      .objectType = objectType,
      .objectHandle = handle,
      .pObjectName = nameCopy.c_str()
    };

    m_device.setDebugUtilsObjectNameEXT(nameInfo);
  }

  void LogicalDevice::retire(std::shared_ptr<void> resource)
  {
    // The device is gone, so what this holds could not be destroyed properly any more
    assert(!m_shutDown && "a resource was retired after the device was shut down");

    m_retiredResources->push(std::move(resource));
  }

  void LogicalDevice::beginFrameDestruction(const uint64_t frameNumber,
                                            const uint64_t lastCompletedFrame)
  {
    m_retiredResources->beginFrame(frameNumber, lastCompletedFrame);
  }

  void LogicalDevice::destroyRetiredResources()
  {
    m_retiredResources->destroyAll();
  }

  vk::Queue LogicalDevice::getGraphicsQueue() const
  {
    return *m_graphicsQueue;
  }

  vk::Queue LogicalDevice::getPresentQueue() const
  {
    return *m_presentQueue;
  }

  vk::Queue LogicalDevice::getComputeQueue() const
  {
    return *m_computeQueue;
  }

  void LogicalDevice::submitToGraphicsQueue(const vk::SubmitInfo2& submitInfo) const
  {
    m_graphicsQueue.submit2(submitInfo);
  }

  void LogicalDevice::submitToComputeQueue(const vk::SubmitInfo2& submitInfo) const
  {
    m_computeQueue.submit2(submitInfo);
  }

  vk::Result LogicalDevice::queuePresent(const vk::PresentInfoKHR& presentInfo) const
  {
    // eErrorOutOfDateKHR is returned (not thrown) thanks to
    // VULKAN_HPP_HANDLE_ERROR_OUT_OF_DATE_AS_SUCCESS, so callers can recreate the swapchain.
    return m_presentQueue.presentKHR(presentInfo);
  }

  std::pair<vk::Result, uint32_t> LogicalDevice::acquireNextImage(const vk::AcquireNextImageInfoKHR& acquireInfo) const
  {
    auto [result, imageIndex] = m_device.acquireNextImage2KHR(acquireInfo);

    return { result, imageIndex };
  }

  vk::raii::Semaphore LogicalDevice::createSemaphore(const vk::SemaphoreCreateInfo& semaphoreCreateInfo) const
  {
    return m_device.createSemaphore(semaphoreCreateInfo);
  }

  void LogicalDevice::waitSemaphores(const vk::SemaphoreWaitInfo& waitInfo) const
  {
    const auto result = m_device.waitSemaphores(waitInfo, UINT64_MAX);
    assert(result == vk::Result::eSuccess);
  }

  void LogicalDevice::signalSemaphore(const vk::SemaphoreSignalInfo& signalInfo) const
  {
    m_device.signalSemaphore(signalInfo);
  }

  uint32_t LogicalDevice::getMaxFramesInFlight() const
  {
    return m_maxFramesInFlight;
  }

  vk::raii::CommandPool LogicalDevice::createCommandPool(const vk::CommandPoolCreateInfo& commandPoolCreateInfo) const
  {
    return m_device.createCommandPool(commandPoolCreateInfo);
  }

  std::vector<vk::raii::DescriptorSet> LogicalDevice::allocateDescriptorSets(const vk::DescriptorSetAllocateInfo& descriptorSetAllocateInfo) const
  {
    return m_device.allocateDescriptorSets(descriptorSetAllocateInfo);
  }

  void LogicalDevice::freeDescriptorSets(const vk::DescriptorPool descriptorPool,
                                         const std::vector<vk::DescriptorSet>& descriptorSets) const
  {
    m_device.getDispatcher()->vkFreeDescriptorSets(
      *m_device,
      descriptorPool,
      static_cast<uint32_t>(descriptorSets.size()),
      reinterpret_cast<const VkDescriptorSet*>(descriptorSets.data())
    );
  }

  void LogicalDevice::updateDescriptorSets(const vk::ArrayProxy<const vk::WriteDescriptorSet>& writeDescriptorSets) const
  {
    m_device.updateDescriptorSets(writeDescriptorSets, nullptr);
  }

  vk::raii::Buffer LogicalDevice::createBuffer(const vk::BufferCreateInfo& bufferCreateInfo) const
  {
    return m_device.createBuffer(bufferCreateInfo);
  }

  void LogicalDevice::allocateMemory(const vk::MemoryAllocateInfo& memoryAllocateInfo,
                                     vk::raii::DeviceMemory& deviceMemory) const
  {
    deviceMemory = m_device.allocateMemory(memoryAllocateInfo);
  }

  namespace {

    constexpr vk::DeviceSize s_maxPooledBytes = 256ull * 1024 * 1024;

    // Blocks above this are allocated at their exact size and freed rather than pooled: rounding them would waste the
    // most, and they recur too rarely to be worth holding.
    constexpr vk::DeviceSize s_maxPooledBlockBytes = 16ull * 1024 * 1024;

    // Sizes within a quarter octave share a rounded size, so meshes of similar size reuse each other's memory.
    [[nodiscard]] vk::DeviceSize roundPooledSize(const vk::DeviceSize size)
    {
      if (size > s_maxPooledBlockBytes)
      {
        return size;
      }

      const vk::DeviceSize step = std::max<vk::DeviceSize>(std::bit_floor(size) / 4, 4096);

      return (size + step - 1) / step * step;
    }

  } // namespace

  PooledMemory LogicalDevice::allocatePooledMemory(const vk::DeviceSize requiredSize,
                                                   const uint32_t memoryTypeIndex,
                                                   const bool deviceAddress)
  {
    const PooledMemoryKey key { memoryTypeIndex, roundPooledSize(requiredSize), deviceAddress };

    {
      const std::lock_guard lock(m_poolMutex);

      if (const auto found = m_memoryPool.find(key); found != m_memoryPool.end() && !found->second.empty())
      {
        PooledBlock block = std::move(found->second.back());
        found->second.pop_back();
        m_pooledBytes -= key.size;

        return { this, key, std::move(block) };
      }
    }

    const vk::MemoryAllocateFlagsInfo allocateFlagsInfo {
      .flags = deviceAddress ? vk::MemoryAllocateFlagBits::eDeviceAddress : vk::MemoryAllocateFlags{}
    };

    const vk::MemoryAllocateInfo allocateInfo {
      .pNext = &allocateFlagsInfo,
      .allocationSize = key.size,
      .memoryTypeIndex = memoryTypeIndex
    };

    PooledBlock block;

    try
    {
      allocateMemory(allocateInfo, block.memory);
    }
    catch (const vk::OutOfDeviceMemoryError&)
    {
      // Idle pooled blocks may be what is holding the memory: free them all and try once more.
      trimPool();
      allocateMemory(allocateInfo, block.memory);
    }

    return { this, key, std::move(block) };
  }

  void LogicalDevice::releaseToPool(const PooledMemoryKey& key,
                                    PooledBlock&& block) noexcept
  {
    try
    {
      // What storeInPool returns is freed at the end of this statement, after it has released the lock.
      static_cast<void>(storeInPool(key, std::move(block)));
    }
    catch (...)
    {
      // Out of host memory while pooling: the block is simply freed instead, when the caller's block goes out of scope.
    }
  }

  std::vector<PooledBlock> LogicalDevice::storeInPool(const PooledMemoryKey& key,
                                                      PooledBlock&& block)
  {
    std::vector<PooledBlock> evicted;
    const std::lock_guard lock(m_poolMutex);

    if (key.size > s_maxPooledBlockBytes)
    {
      evicted.push_back(std::move(block));
      return evicted;
    }

    // Make room by evicting other idle blocks, so a pool full of sizes that stopped recurring still takes new ones.
    for (auto bucket = m_memoryPool.begin(); bucket != m_memoryPool.end() && m_pooledBytes + key.size > s_maxPooledBytes;)
    {
      while (!bucket->second.empty() && m_pooledBytes + key.size > s_maxPooledBytes)
      {
        evicted.push_back(std::move(bucket->second.back()));
        bucket->second.pop_back();
        m_pooledBytes -= bucket->first.size;
      }

      bucket = bucket->second.empty() ? m_memoryPool.erase(bucket) : std::next(bucket);
    }

    m_memoryPool[key].push_back(std::move(block));
    m_pooledBytes += key.size;

    return evicted;
  }

  void LogicalDevice::trimPool()
  {
    // The taken blocks are freed when the returned map is destroyed, after takePool has released the lock.
    static_cast<void>(takePool());
  }

  std::map<PooledMemoryKey, std::vector<PooledBlock>> LogicalDevice::takePool()
  {
    const std::lock_guard lock(m_poolMutex);

    m_pooledBytes = 0;

    return std::exchange(m_memoryPool, {});
  }

  vk::raii::Sampler LogicalDevice::createSampler(const vk::SamplerCreateInfo& samplerCreateInfo) const
  {
    return m_device.createSampler(samplerCreateInfo);
  }

  vk::raii::ImageView LogicalDevice::createImageView(const vk::ImageViewCreateInfo& imageViewCreateInfo) const
  {
    return m_device.createImageView(imageViewCreateInfo);
  }

  vk::raii::Image LogicalDevice::createImage(const vk::ImageCreateInfo& imageCreateInfo) const
  {
    return m_device.createImage(imageCreateInfo);
  }

  vk::raii::ShaderModule LogicalDevice::createShaderModule(const vk::ShaderModuleCreateInfo& shaderModuleCreateInfo) const
  {
    return m_device.createShaderModule(shaderModuleCreateInfo);
  }

  vk::raii::SwapchainKHR LogicalDevice::createSwapchain(const vk::SwapchainCreateInfoKHR& swapchainCreateInfo) const
  {
    return m_device.createSwapchainKHR(swapchainCreateInfo);
  }

  vk::raii::Framebuffer LogicalDevice::createFramebuffer(const vk::FramebufferCreateInfo& framebufferCreateInfo) const
  {
    return m_device.createFramebuffer(framebufferCreateInfo);
  }

  vk::raii::PipelineLayout LogicalDevice::createPipelineLayout(const vk::PipelineLayoutCreateInfo& pipelineLayoutCreateInfo) const
  {
    return m_device.createPipelineLayout(pipelineLayoutCreateInfo);
  }

  vk::raii::Pipeline LogicalDevice::createPipeline(const vk::GraphicsPipelineCreateInfo& graphicsPipelineCreateInfo) const
  {
    return m_device.createGraphicsPipeline(nullptr, graphicsPipelineCreateInfo, nullptr);
  }

  vk::raii::Pipeline LogicalDevice::createPipeline(const vk::ComputePipelineCreateInfo& computePipelineCreateInfo) const
  {
    return m_device.createComputePipeline(nullptr, computePipelineCreateInfo, nullptr);
  }

  vk::raii::Pipeline LogicalDevice::createPipeline(const vk::RayTracingPipelineCreateInfoKHR& rayTracingPipelineCreateInfo) const
  {
    return m_device.createRayTracingPipelineKHR(nullptr, nullptr, rayTracingPipelineCreateInfo, nullptr);
  }

  vk::DeviceAddress LogicalDevice::getBufferDeviceAddress(const vk::Buffer buffer) const
  {
    const vk::BufferDeviceAddressInfo bufferDeviceAddressInfo {
      .buffer = buffer
    };

    return m_device.getBufferAddress(bufferDeviceAddressInfo);
  }

  vk::raii::AccelerationStructureKHR LogicalDevice::createAccelerationStructure(const vk::AccelerationStructureCreateInfoKHR& accelerationStructureCreateInfo) const
  {
    return m_device.createAccelerationStructureKHR(accelerationStructureCreateInfo, nullptr);
  }

  void LogicalDevice::getAccelerationStructureBuildSizes(const vk::AccelerationStructureBuildGeometryInfoKHR& accelerationStructureBuildGeometryInfo,
                                                         const uint32_t maxPrimitiveCounts,
                                                         vk::AccelerationStructureBuildSizesInfoKHR& accelerationStructureBuildSizesInfo) const
  {
    accelerationStructureBuildSizesInfo = m_device.getAccelerationStructureBuildSizesKHR(
      vk::AccelerationStructureBuildTypeKHR::eDevice,
      accelerationStructureBuildGeometryInfo,
      maxPrimitiveCounts
    );
  }

  vk::AccelerationStructureBuildSizesInfoKHR LogicalDevice::getAccelerationStructureBuildSizes(
    const vk::AccelerationStructureBuildGeometryInfoKHR& accelerationStructureBuildGeometryInfo,
    const vk::ArrayProxy<const uint32_t> maxPrimitiveCounts) const
  {
    return m_device.getAccelerationStructureBuildSizesKHR(
      vk::AccelerationStructureBuildTypeKHR::eDevice,
      accelerationStructureBuildGeometryInfo,
      maxPrimitiveCounts
    );
  }

  vk::DeviceAddress LogicalDevice::getAccelerationStructureDeviceAddress(const vk::AccelerationStructureDeviceAddressInfoKHR* accelerationStructureDeviceAddressInfo) const
  {
    return m_device.getAccelerationStructureAddressKHR(*accelerationStructureDeviceAddressInfo);
  }

  void LogicalDevice::allocateCommandBuffers(const vk::CommandBufferAllocateInfo& commandBufferAllocateInfo,
                                             std::vector<vk::raii::CommandBuffer>& commandBuffers) const
  {
    commandBuffers = m_device.allocateCommandBuffers(commandBufferAllocateInfo);
  }

  vk::raii::DescriptorPool LogicalDevice::createDescriptorPool(const vk::DescriptorPoolCreateInfo& descriptorPoolCreateInfo) const
  {
    return m_device.createDescriptorPool(descriptorPoolCreateInfo);
  }

  vk::raii::DescriptorSetLayout LogicalDevice::createDescriptorSetLayout(const vk::DescriptorSetLayoutCreateInfo& descriptorSetLayoutCreateInfo) const
  {
    return m_device.createDescriptorSetLayout(descriptorSetLayoutCreateInfo);
  }

  void LogicalDevice::createDevice()
  {
    auto queueFamilyIndices = m_physicalDevice->getQueueFamilies();

    std::vector<vk::DeviceQueueCreateInfo> queueCreateInfos;
    std::set uniqueQueueFamilies = {
      queueFamilyIndices.graphicsFamily.value(),
      queueFamilyIndices.presentFamily.value(),
      queueFamilyIndices.computeFamily.value()
    };

    float queuePriority = 1.0f;
    for (uint32_t queueFamily : uniqueQueueFamilies)
    {
      const vk::DeviceQueueCreateInfo queueCreateInfo {
        .queueFamilyIndex = queueFamily,
        .queueCount = 1,
        .pQueuePriorities = &queuePriority
      };

      queueCreateInfos.push_back(queueCreateInfo);
    }

    auto enabledFeatures = PhysicalDevice::makeEnabledFeatures(m_physicalDevice->supportsRayTracing(),
                                                                m_physicalDevice->supportsRelaxedExtendedInstruction(),
                                                                m_physicalDevice->supportsHostQueryReset());

    auto extensions = std::vector(deviceExtensions.begin(), deviceExtensions.end());

    if (m_physicalDevice->supportsRayTracing())
    {
      extensions.insert(extensions.end(), rayTracingDeviceExtensions.begin(), rayTracingDeviceExtensions.end());
    }

    if (m_physicalDevice->supportsRelaxedExtendedInstruction())
    {
      extensions.push_back(relaxedExtendedInstructionExtension);
    }

    if (m_physicalDevice->supportsMemoryBudget())
    {
      extensions.push_back(memoryBudgetExtension);
    }

    const vk::DeviceCreateInfo createInfo {
      .pNext = &enabledFeatures.get<vk::PhysicalDeviceFeatures2>(),
      .queueCreateInfoCount = static_cast<uint32_t>(queueCreateInfos.size()),
      .pQueueCreateInfos = queueCreateInfos.data(),
      .enabledExtensionCount = static_cast<uint32_t>(extensions.size()),
      .ppEnabledExtensionNames = extensions.data()
    };

    m_device = m_physicalDevice->createLogicalDevice(createInfo);
    VULKAN_HPP_DEFAULT_DISPATCHER.init(*m_device);

    m_computeQueue = m_device.getQueue(queueFamilyIndices.computeFamily.value(), 0);
    m_graphicsQueue = m_device.getQueue(queueFamilyIndices.graphicsFamily.value(), 0);
    m_presentQueue = m_device.getQueue(queueFamilyIndices.presentFamily.value(), 0);

    // One VkQueue is never named twice: a shared queue keeps the first name
    setObjectName(*m_graphicsQueue, "Graphics queue");

    if (*m_computeQueue != *m_graphicsQueue)
    {
      setObjectName(*m_computeQueue, "Compute queue");
    }

    if (*m_presentQueue != *m_graphicsQueue && *m_presentQueue != *m_computeQueue)
    {
      setObjectName(*m_presentQueue, "Present queue");
    }
  }

} // namespace vke