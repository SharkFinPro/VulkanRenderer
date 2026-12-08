#ifndef VKE_LOGICALDEVICE_H
#define VKE_LOGICALDEVICE_H

#include "PooledMemory.h"
#include "PooledMemoryKey.h"
#include "ResourceKind.h"
#include "utilities/ShutdownRegistry.h"
#include <vulkan/vulkan_raii.hpp>
#include <array>
#include <atomic>
#include <map>
#include <memory>
#include <mutex>
#include <span>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

namespace vke {

  class DeferredDestructionQueue;
  class DeviceObject;
  class PhysicalDevice;

  class LogicalDevice {
  public:
    explicit LogicalDevice(const std::shared_ptr<PhysicalDevice>& physicalDevice,
                           bool debugUtilsEnabled = false);

    ~LogicalDevice();

    [[nodiscard]] std::shared_ptr<PhysicalDevice> getPhysicalDevice() const;

    void waitIdle() const;

    [[nodiscard]] bool debugUtilsEnabled() const;

    // Names the handle in validation messages and graphics debugger captures; does nothing without VK_EXT_debug_utils.
    template<typename Handle>
    void setObjectName(const Handle handle,
                       const std::string_view name) const
    {
      using CType = typename Handle::CType;

      const auto cHandle = static_cast<CType>(handle);

      if constexpr (std::is_pointer_v<CType>)
      {
        setObjectName(Handle::objectType, reinterpret_cast<uint64_t>(cHandle), name);
      }
      else
      {
        setObjectName(Handle::objectType, static_cast<uint64_t>(cHandle), name);
      }
    }

    // Ends the device's life: waits until it is idle, destroys what was retired, shuts down every registered
    // DeviceObject (newest first, so an object goes before what it was built from), empties the memory pool and destroys
    // the Vulkan device. The object stays valid but inert: queues and creation functions must not be used afterwards,
    // and retiring is an error. Idempotent; the destructor calls it, but the engine calls it explicitly, after its own
    // subsystems, so the device goes before the instance whatever the application still holds.
    void shutdown();

    [[nodiscard]] bool isShutDown() const;

    // Calls shutdown() on every registered DeviceObject, newest first, with the device idle. shutdown() does this too;
    // the engine calls it earlier, while ImGui still exists, since textures remove their ImGui descriptor sets.
    void shutdownObjects();

    // Keeps a resource the GPU may still use alive until the last frame that could reference it has
    // completed, then destroys it. Never waits on the device.
    void retire(std::shared_ptr<void> resource);

    // Moves handles (raii objects, a vector of them, a struct of them) into the retire queue. Members of a
    // struct are destroyed in reverse declaration order.
    template <typename T>
    void retireHandles(T&& handles)
    {
      retire(std::make_shared<std::decay_t<T>>(std::forward<T>(handles)));
    }

    // Called once per frame by the frame scheduler.
    void beginFrameDestruction(uint64_t frameNumber,
                               uint64_t lastCompletedFrame);

    // Destroys everything retired so far. Requires an idle device.
    void destroyRetiredResources();

    [[nodiscard]] vk::Queue getGraphicsQueue() const;
    [[nodiscard]] vk::Queue getPresentQueue() const;
    [[nodiscard]] vk::Queue getComputeQueue() const;

    void submitToGraphicsQueue(const vk::SubmitInfo2& submitInfo) const;

    void submitToComputeQueue(const vk::SubmitInfo2& submitInfo) const;

    vk::Result queuePresent(const vk::PresentInfoKHR& presentInfo) const;

    [[nodiscard]] std::pair<vk::Result, uint32_t> acquireNextImage(const vk::AcquireNextImageInfoKHR& acquireInfo) const;

    [[nodiscard]] vk::raii::Semaphore createSemaphore(const vk::SemaphoreCreateInfo& semaphoreCreateInfo) const;

    void waitSemaphores(const vk::SemaphoreWaitInfo& waitInfo) const;

    void signalSemaphore(const vk::SemaphoreSignalInfo& signalInfo) const;

    [[nodiscard]] uint32_t getMaxFramesInFlight() const;

    // Registered (not yet destroyed or shut down) DeviceObjects of a kind.
    [[nodiscard]] uint32_t getResidentCount(ResourceKind kind) const;

    // Requires the hostQueryReset feature for reset (PhysicalDevice::supportsHostQueryReset).
    [[nodiscard]] vk::raii::QueryPool createQueryPool(const vk::QueryPoolCreateInfo& queryPoolCreateInfo) const;

    // Reads 64-bit results with availability, two values per query, without waiting. Returns false when no result
    // was read (the call failed); a query whose availability value is 0 was not written.
    bool getQueryPoolResults(vk::QueryPool queryPool,
                             uint32_t firstQuery,
                             uint32_t queryCount,
                             std::span<uint64_t> resultsWithAvailability) const;

    [[nodiscard]] vk::raii::CommandPool createCommandPool(const vk::CommandPoolCreateInfo& commandPoolCreateInfo) const;

    void allocateCommandBuffers(const vk::CommandBufferAllocateInfo& commandBufferAllocateInfo,
                                std::vector<vk::raii::CommandBuffer>& commandBuffers) const;

    [[nodiscard]] vk::raii::DescriptorPool createDescriptorPool(const vk::DescriptorPoolCreateInfo& descriptorPoolCreateInfo) const;

    [[nodiscard]] vk::raii::DescriptorSetLayout createDescriptorSetLayout(const vk::DescriptorSetLayoutCreateInfo& descriptorSetLayoutCreateInfo) const;

    [[nodiscard]] std::vector<vk::raii::DescriptorSet> allocateDescriptorSets(const vk::DescriptorSetAllocateInfo& descriptorSetAllocateInfo) const;

    void freeDescriptorSets(vk::DescriptorPool descriptorPool,
                            const std::vector<vk::DescriptorSet>& descriptorSets) const;

    void updateDescriptorSets(const vk::ArrayProxy<const vk::WriteDescriptorSet>& writeDescriptorSets) const;

    [[nodiscard]] vk::raii::Buffer createBuffer(const vk::BufferCreateInfo& bufferCreateInfo) const;

    void allocateMemory(const vk::MemoryAllocateInfo& memoryAllocateInfo,
                        vk::raii::DeviceMemory& deviceMemory) const;

    // Memory for a buffer whose memory is recycled instead of freed: the size is rounded up so blocks of similar
    // buffers are interchangeable, and a block that is destroyed goes back to the pool for the next request with the
    // same key. Skips the driver's allocation, which dominates creating many small meshes.
    [[nodiscard]] PooledMemory allocatePooledMemory(vk::DeviceSize requiredSize,
                                                    uint32_t memoryTypeIndex,
                                                    bool deviceAddress);

    // For PooledMemory: takes a block back, evicting other idle blocks when the pool is full. A block larger than the
    // pooled size limit, or one that cannot be stored, is freed instead.
    void releaseToPool(const PooledMemoryKey& key,
                       PooledBlock&& block) noexcept;

    // Frees every idle pooled block.
    void trimPool();

    [[nodiscard]] vk::raii::Sampler createSampler(const vk::SamplerCreateInfo& samplerCreateInfo) const;

    [[nodiscard]] vk::raii::ImageView createImageView(const vk::ImageViewCreateInfo& imageViewCreateInfo) const;

    [[nodiscard]] vk::raii::Image createImage(const vk::ImageCreateInfo& imageCreateInfo) const;

    [[nodiscard]] vk::raii::ShaderModule createShaderModule(const vk::ShaderModuleCreateInfo& shaderModuleCreateInfo) const;

    [[nodiscard]] vk::raii::SwapchainKHR createSwapchain(const vk::SwapchainCreateInfoKHR& swapchainCreateInfo) const;

    [[nodiscard]] vk::raii::Framebuffer createFramebuffer(const vk::FramebufferCreateInfo& framebufferCreateInfo) const;

    [[nodiscard]] vk::raii::PipelineLayout createPipelineLayout(const vk::PipelineLayoutCreateInfo& pipelineLayoutCreateInfo) const;

    [[nodiscard]] vk::raii::Pipeline createPipeline(const vk::GraphicsPipelineCreateInfo& graphicsPipelineCreateInfo) const;

    [[nodiscard]] vk::raii::Pipeline createPipeline(const vk::ComputePipelineCreateInfo& computePipelineCreateInfo) const;

    [[nodiscard]] vk::raii::Pipeline createPipeline(const vk::RayTracingPipelineCreateInfoKHR& rayTracingPipelineCreateInfo) const;

    [[nodiscard]] vk::DeviceAddress getBufferDeviceAddress(vk::Buffer buffer) const;

    [[nodiscard]] vk::raii::AccelerationStructureKHR createAccelerationStructure(const vk::AccelerationStructureCreateInfoKHR& accelerationStructureCreateInfo) const;

    void getAccelerationStructureBuildSizes(const vk::AccelerationStructureBuildGeometryInfoKHR& accelerationStructureBuildGeometryInfo,
                                            uint32_t maxPrimitiveCounts,
                                            vk::AccelerationStructureBuildSizesInfoKHR& accelerationStructureBuildSizesInfo) const;

    // For a build of several geometries, one maximum primitive count each
    [[nodiscard]] vk::AccelerationStructureBuildSizesInfoKHR getAccelerationStructureBuildSizes(
      const vk::AccelerationStructureBuildGeometryInfoKHR& accelerationStructureBuildGeometryInfo,
      vk::ArrayProxy<const uint32_t> maxPrimitiveCounts) const;

    [[nodiscard]] vk::DeviceAddress getAccelerationStructureDeviceAddress(const vk::AccelerationStructureDeviceAddressInfoKHR* accelerationStructureDeviceAddressInfo) const;

    friend class ImGuiInstance;
    friend class DeviceObject;

  private:
    std::shared_ptr<PhysicalDevice> m_physicalDevice;

    vk::raii::Device m_device = nullptr;

    // Declared after m_device so retired resources are destroyed before the device.
    std::unique_ptr<DeferredDestructionQueue> m_retiredResources;

    // Declared after m_device so the blocks are freed before the device. Retired blocks return here from the deferred
    // queue, which the destructor empties in its body while this is still alive.
    std::mutex m_poolMutex;
    std::map<PooledMemoryKey, std::vector<PooledBlock>> m_memoryPool;
    vk::DeviceSize m_pooledBytes = 0;

    // Stores the block under the lock and returns what must be freed (evicted blocks, or the block itself when it is
    // too large to pool), so the caller frees them after the lock is released.
    [[nodiscard]] std::vector<PooledBlock> storeInPool(const PooledMemoryKey& key,
                                                       PooledBlock&& block);

    // Empties the pool under the lock and returns its blocks for the caller to free.
    [[nodiscard]] std::map<PooledMemoryKey, std::vector<PooledBlock>> takePool();

    ShutdownRegistry<DeviceObject> m_objects;

    std::array<std::atomic<uint32_t>, resourceKindCount> m_residentCounts {};

    bool m_shutDown = false;

    bool m_debugUtilsEnabled = false;

    void setObjectName(vk::ObjectType objectType,
                       uint64_t handle,
                       std::string_view name) const;

    [[nodiscard]] uint64_t registerObject(DeviceObject* object,
                                          ResourceKind kind);

    void unregisterObject(uint64_t id,
                          ResourceKind kind);

    vk::raii::Queue m_graphicsQueue = nullptr;
    vk::raii::Queue m_presentQueue = nullptr;
    vk::raii::Queue m_computeQueue = nullptr;

    uint8_t m_maxFramesInFlight = 2;

    void createDevice();
  };

} // namespace vke

#endif //VKE_LOGICALDEVICE_H
