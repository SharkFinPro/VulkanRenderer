#include "LogicalDevice.h"
#include "DeferredDestructionQueue.h"
#include "MemoryBudget.h"
#include "MemoryShortage.h"
#include "components/logicalDevice/DeviceObject.h"
#include "components/instance/Instance.h"
#include "components/physicalDevice/PhysicalDevice.h"
#include <algorithm>
#include <array>
#include <cassert>
#include <iostream>
#include <set>
#include <string>

namespace vke {

  namespace {

    // The types vulkan-hpp throws for these results, since callers catch by type
    [[noreturn]] void throwOutOfMemory(const vk::Result result,
                                       const std::string& message)
    {
      switch (result)
      {
        case vk::Result::eErrorOutOfHostMemory: throw vk::OutOfHostMemoryError(message);
        case vk::Result::eErrorTooManyObjects: throw vk::TooManyObjectsError(message);
        default: throw vk::OutOfDeviceMemoryError(message);
      }
    }

  } // namespace

  LogicalDevice::LogicalDevice(const std::shared_ptr<PhysicalDevice>& physicalDevice,
                               const bool debugUtilsEnabled,
                               const uint64_t requestedMemoryBudget,
                               const LightingSpace lightingSpace)
    : m_physicalDevice(physicalDevice),
      m_requestedMemoryBudget(requestedMemoryBudget),
      m_debugUtilsEnabled(debugUtilsEnabled),
      m_lightingSpace(lightingSpace)
  {
    createDevice();

    m_memoryAllocator = std::make_unique<DeviceMemoryAllocator>(
      m_device, physicalDevice->getMemoryProperties(), physicalDevice->getMaxMemoryAllocationSize(),
      physicalDevice->getDeviceProperties().limits.maxMemoryAllocationCount);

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

    m_memoryAllocator->shutdown();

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

  void LogicalDevice::addTextureBytes(const int64_t residentBytes,
                                      const int64_t compressedBytes,
                                      const int64_t fullBytes)
  {
    m_textureResidentBytes += residentBytes;
    m_textureCompressedBytes += compressedBytes;
    m_textureFullBytes += fullBytes;
  }

  void LogicalDevice::addGeometryBytes(const int64_t residentBytes,
                                       const int64_t fullBytes)
  {
    m_geometryResidentBytes += residentBytes;
    m_geometryFullBytes += fullBytes;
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

  void LogicalDevice::retireFromPreviousFrame(std::shared_ptr<void> resource)
  {
    assert(m_frameProgress && m_frameProgress(false).recording && "only a frame being recorded has a previous one");

    m_retiredResources->pushFromPreviousFrame(std::move(resource));
  }

  void LogicalDevice::beginFrameDestruction(const uint64_t frameNumber,
                                            const uint64_t lastCompletedFrame)
  {
    m_retiredResources->beginFrame(frameNumber, lastCompletedFrame);
  }

  void LogicalDevice::setFrameProgress(std::function<FrameProgress(bool waitForSubmitted)> frameProgress)
  {
    m_frameProgress = std::move(frameProgress);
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

  PooledMemory LogicalDevice::allocateMemory(const MemoryRequest& request)
  {
    PooledMemory memory;
    vk::Result result = tryAllocateMemory(request, memory);

    if (result == vk::Result::eSuccess)
    {
      return memory;
    }

    const auto attempt = [this, &request, &memory, &result] {
      result = tryAllocateMemory(request, memory);
      return result == vk::Result::eSuccess;
    };

    const auto drain = [this](const bool waitForSubmitted) {
      return drainRetiredResources(waitForSubmitted);
    };

    if (!m_memoryReclaimer.retry(request.recovery, request.size, attempt, drain, [this] { return isBetweenFrames(); }))
    {
      // Describing it asks the driver, which a caller that falls back has no use for
      throwOutOfMemory(result, request.recovery == MemoryRecovery::none ? "No memory" : describeShortage(request));
    }

    return memory;
  }

  vk::Result LogicalDevice::tryAllocateMemory(const MemoryRequest& request,
                                              PooledMemory& memory)
  {
    try
    {
      memory = m_memoryAllocator->allocate(request);
    }
    catch (const vk::SystemError& error)
    {
      if (!isOutOfMemory(error))
      {
        throw;
      }

      return static_cast<vk::Result>(error.code().value());
    }

    return vk::Result::eSuccess;
  }

  size_t LogicalDevice::drainRetiredResources(const bool waitForSubmitted)
  {
    // With nothing retired, waiting would free nothing
    if (!m_frameProgress || m_retiredResources->empty())
    {
      return 0;
    }

    return m_retiredResources->destroyCompleted(m_frameProgress(waitForSubmitted).completedFrame);
  }

  bool LogicalDevice::isBetweenFrames() const
  {
    return m_frameProgress && !m_frameProgress(false).recording;
  }

  void LogicalDevice::destroyRetiredBetweenFrames()
  {
    assert(isBetweenFrames() && "a frame being recorded may use what it retired");

    drainRetiredResources(true);
  }

  uint64_t LogicalDevice::addMemoryReclaimer(MemoryReclaimer::Reclaim reclaim)
  {
    return m_memoryReclaimer.add(std::move(reclaim));
  }

  void LogicalDevice::removeMemoryReclaimer(const uint64_t id)
  {
    m_memoryReclaimer.remove(id);
  }

  std::string LogicalDevice::describeShortage(const MemoryRequest& request) const
  {
    const vk::PhysicalDeviceMemoryProperties properties = m_physicalDevice->getMemoryProperties();
    const FrameStatistics::Memory memory = queryMemoryUsage();

    return describeMemoryShortage({
      .requestBytes = request.size,
      .image = !request.linear || request.dedicatedImage,
      .deviceLocal = static_cast<bool>(properties.memoryTypes[request.memoryType].propertyFlags &
                                       vk::MemoryPropertyFlagBits::eDeviceLocal),
      .engineUsedBytes = memory.engineUsedBytes,
      .engineReservedBytes = memory.engineReservedBytes,
      .allocationCount = memory.allocationCount,
      .maxAllocationCount = memory.maxAllocationCount,
      .usageBytes = budgetedUsage(memory),
      .budgetBytes = memory.effectiveBudgetBytes
    });
  }

  void LogicalDevice::updateMemoryUsage()
  {
    m_memoryUsage = queryMemoryUsage();

    if (m_memoryUsage.pressure == MemoryPressure::overBudget && !m_warnedOverBudget)
    {
      m_warnedOverBudget = true;

      constexpr uint64_t mebibyte = 1024 * 1024;

      std::cerr << "Device memory use (" << budgetedUsage(m_memoryUsage) / mebibyte << " MiB) is past its budget ("
                << m_memoryUsage.effectiveBudgetBytes / mebibyte << " MiB); frames may slow down or run out of memory"
                << std::endl;
    }
  }

  const FrameStatistics::Memory& LogicalDevice::getMemoryUsage() const
  {
    return m_memoryUsage;
  }

  uint64_t LogicalDevice::getUsedMemory() const
  {
    return budgetedUsage(m_memoryUsage);
  }

  uint64_t LogicalDevice::trimMemory()
  {
    return m_memoryAllocator->trim();
  }

  uint64_t LogicalDevice::getMemoryRoom() const
  {
    return memoryRoom(budgetedUsage(m_memoryUsage), m_memoryUsage.effectiveBudgetBytes);
  }

  FrameStatistics::Memory LogicalDevice::queryMemoryUsage() const
  {
    const MemoryStatistics engine = m_memoryAllocator->getStatistics();

    FrameStatistics::Memory memory = m_physicalDevice->getMemoryUsage();
    memory.engineUsedBytes = engine.usedBytes;
    memory.engineReservedBytes = engine.reservedBytes;
    memory.engineDeviceLocalBytes = engine.deviceLocalReservedBytes;
    memory.allocationCount = engine.allocationCount;
    memory.maxAllocationCount = engine.maxAllocationCount;
    memory.textureResidentBytes = static_cast<uint64_t>(m_textureResidentBytes);
    memory.textureCompressedBytes = static_cast<uint64_t>(m_textureCompressedBytes);
    memory.textureFullBytes = static_cast<uint64_t>(m_textureFullBytes);
    memory.geometryResidentBytes = static_cast<uint64_t>(m_geometryResidentBytes);
    memory.geometryFullBytes = static_cast<uint64_t>(m_geometryFullBytes);
    memory.textureSpareBytes = engine.streamedSpareBytes;

    memory.effectiveBudgetBytes = effectiveMemoryBudget(memory.budgetAvailable, memory.deviceLocalBudgetBytes,
                                                        m_requestedMemoryBudget);
    memory.pressure = memoryPressure(budgetedUsage(memory), memory.effectiveBudgetBytes);

    return memory;
  }

  uint64_t LogicalDevice::budgetedUsage(const FrameStatistics::Memory& memory)
  {
    return memory.budgetAvailable ? memory.deviceLocalUsageBytes : memory.engineDeviceLocalBytes;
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

  vk::StructureChain<vk::MemoryRequirements2, vk::MemoryDedicatedRequirements> LogicalDevice::getImageMemoryRequirements(
    const vk::Image image) const
  {
    return m_device.getImageMemoryRequirements2<vk::MemoryRequirements2, vk::MemoryDedicatedRequirements>({
      .image = image
    });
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
    const QueueFamilyIndices queueFamilyIndices = m_physicalDevice->getQueueFamilies();
    const std::set uniqueQueueFamilies = {
      queueFamilyIndices.graphicsFamily.value(),
      queueFamilyIndices.presentFamily.value(),
      queueFamilyIndices.computeFamily.value()
    };

    constexpr float queuePriority = 1.0f;
    std::vector<vk::DeviceQueueCreateInfo> queueCreateInfos;

    for (const uint32_t queueFamily : uniqueQueueFamilies)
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
                                                                m_physicalDevice->supportsHostQueryReset(),
                                                                m_physicalDevice->supportsTextureCompression());

    const std::vector<const char*> extensions = findEnabledExtensions();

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

    nameQueues();
  }

  std::vector<const char*> LogicalDevice::findEnabledExtensions() const
  {
    std::vector<const char*> extensions(deviceExtensions.begin(), deviceExtensions.end());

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

    return extensions;
  }

  void LogicalDevice::nameQueues() const
  {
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