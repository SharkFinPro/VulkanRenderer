#ifndef VKE_LOGICALDEVICE_H
#define VKE_LOGICALDEVICE_H

#include "DeviceMemoryAllocator.h"
#include "MemoryReclaimer.h"
#include "PooledMemory.h"
#include "ResourceKind.h"
#include "components/profiler/FrameStatistics.h"
#include "utilities/LightingSpace.h"
#include "utilities/ShutdownRegistry.h"
#include <vulkan/vulkan_raii.hpp>
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

namespace vke {

  class DeferredDestructionQueue;
  class DeviceObject;
  class PhysicalDevice;

  // Where the frame timeline stands
  struct FrameProgress {
    // Every frame up to this one has finished on the GPU
    uint64_t completedFrame = 0;
    // The current frame has begun and its last submission has not been made
    bool recording = false;
  };

  class LogicalDevice {
  public:
    // requestedMemoryBudget: EngineConfig::Memory::deviceBudgetBytes
    explicit LogicalDevice(const std::shared_ptr<PhysicalDevice>& physicalDevice,
                           bool debugUtilsEnabled = false,
                           uint64_t requestedMemoryBudget = 0,
                           LightingSpace lightingSpace = LightingSpace::display);

    ~LogicalDevice();

    [[nodiscard]] std::shared_ptr<PhysicalDevice> getPhysicalDevice() const;

    void waitIdle() const;

    [[nodiscard]] bool debugUtilsEnabled() const;

    // Here because image formats and pipelines are made from it everywhere; it goes with the switch.
    [[nodiscard]] LightingSpace getLightingSpace() const { return m_lightingSpace; }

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
    // DeviceObject (newest first, so an object goes before what it was built from), frees the device memory and destroys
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

    // The same for a resource the frame being recorded has not used and will not, so that allocateMemory can get its
    // memory back within the frame. Only while a frame is recorded.
    void retireFromPreviousFrame(std::shared_ptr<void> resource);

    // Moves handles (raii objects, a vector of them, a struct of them) into the retire queue. Members of a
    // struct are destroyed in reverse declaration order.
    template <typename T>
    void retireHandles(T&& handles)
    {
      retire(std::make_shared<std::decay_t<T>>(std::forward<T>(handles)));
    }

    // The samples of the views' scene passes, which the pipelines drawn in them and their images are made with.
    // RenderingManager's to set.
    [[nodiscard]] vk::SampleCountFlagBits getSceneSampleCount() const { return m_sceneSampleCount; }

    void setSceneSampleCount(const vk::SampleCountFlagBits sampleCount) { m_sceneSampleCount = sampleCount; }

    // Called once per frame by the frame scheduler.
    void beginFrameDestruction(uint64_t frameNumber,
                               uint64_t lastCompletedFrame);

    // The frame scheduler's, for allocateMemory: reports the progress, having waited for every frame submitted so far when
    // its argument is true. Null to clear.
    void setFrameProgress(std::function<FrameProgress(bool waitForSubmitted)> frameProgress);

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

    // Adds to the texel bytes the 2D textures hold, to the part of them that is compressed and to those of their whole
    // mip chains (FrameStatistics::Memory). Frame thread only.
    void addTextureBytes(int64_t residentBytes,
                         int64_t compressedBytes,
                         int64_t fullBytes);

    // The same for the bytes of the models' levels
    void addGeometryBytes(int64_t residentBytes,
                          int64_t fullBytes);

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

    // A range of a shared block, or a dedicated allocation, for a buffer or image to be bound to (Buffers and Images do
    // both). When there is no memory for it, the frame thread destroys what was retired, waiting for the frames already
    // submitted, has the reclaimers retire what they can, and tries again; other threads, and a request with
    // MemoryRecovery::none, don't. Throws vk::OutOfDeviceMemoryError, vk::OutOfHostMemoryError or
    // vk::TooManyObjectsError (isOutOfMemory), naming the request and the budget unless recovery is none.
    [[nodiscard]] PooledMemory allocateMemory(const MemoryRequest& request);

    // Has reclaim called, between frames, when an allocation fails: it retires memory its owner can do without. Those
    // added later are called when that of the first was not enough. See MemoryReclaimer. Frame thread only; returns the
    // id to remove it with.
    uint64_t addMemoryReclaimer(MemoryReclaimer::Reclaim reclaim);

    void removeMemoryReclaimer(uint64_t id);

    // Whether there are frames and none is being recorded. Frame thread only.
    [[nodiscard]] bool isBetweenFrames() const;

    // Waits for the frames submitted so far and destroys what was retired, for work between frames that replaces much
    // and waits anyway
    void destroyRetiredBetweenFrames();

    // Asks the driver for the memory usage and budget, which takes some microseconds: at the end of each frame, and
    // where a load or preload has to know what the ones before it took. Warns the first time the usage is past the
    // budget. Frame thread only.
    void updateMemoryUsage();

    // As of the last updateMemoryUsage(). Frame thread only.
    [[nodiscard]] const FrameStatistics::Memory& getMemoryUsage() const;

    // What is held against the effective budget, as of the last updateMemoryUsage(). Frame thread only.
    [[nodiscard]] uint64_t getUsedMemory() const;

    // Gives the driver back the blocks nothing is in, which are kept for the next allocations otherwise. Returns their
    // bytes.
    uint64_t trimMemory();

    // What is left of the effective budget, as of the last updateMemoryUsage(). Frame thread only.
    [[nodiscard]] uint64_t getMemoryRoom() const;

    [[nodiscard]] vk::raii::Sampler createSampler(const vk::SamplerCreateInfo& samplerCreateInfo) const;

    [[nodiscard]] vk::raii::ImageView createImageView(const vk::ImageViewCreateInfo& imageViewCreateInfo) const;

    [[nodiscard]] vk::raii::Image createImage(const vk::ImageCreateInfo& imageCreateInfo) const;

    // With whether the driver wants the image in a dedicated allocation
    [[nodiscard]] vk::StructureChain<vk::MemoryRequirements2, vk::MemoryDedicatedRequirements> getImageMemoryRequirements(
      vk::Image image) const;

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

    // Declared after m_device so the blocks are freed before the device, and before the deferred queue, whose
    // resources give their ranges back to it.
    std::unique_ptr<DeviceMemoryAllocator> m_memoryAllocator;

    // Declared after m_device so retired resources are destroyed before the device.
    std::unique_ptr<DeferredDestructionQueue> m_retiredResources;

    std::function<FrameProgress(bool waitForSubmitted)> m_frameProgress;

    MemoryReclaimer m_memoryReclaimer;

    uint64_t m_requestedMemoryBudget = 0;

    FrameStatistics::Memory m_memoryUsage;

    int64_t m_textureResidentBytes = 0;
    int64_t m_textureCompressedBytes = 0;
    int64_t m_textureFullBytes = 0;

    int64_t m_geometryResidentBytes = 0;
    int64_t m_geometryFullBytes = 0;

    bool m_warnedOverBudget = false;

    ShutdownRegistry<DeviceObject> m_objects;

    std::array<std::atomic<uint32_t>, resourceKindCount> m_residentCounts {};

    bool m_shutDown = false;

    bool m_debugUtilsEnabled = false;

    LightingSpace m_lightingSpace = LightingSpace::display;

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

    vk::SampleCountFlagBits m_sceneSampleCount = vk::SampleCountFlagBits::e1;

    // eSuccess with the memory, or how the driver ran out of it
    [[nodiscard]] vk::Result tryAllocateMemory(const MemoryRequest& request,
                                               PooledMemory& memory);

    // Destroys the retired resources whose frames have finished; see MemoryReclaimer::retry
    size_t drainRetiredResources(bool waitForSubmitted);

    // The message of a request that failed for good; asks the driver for the usage and budget at that moment
    [[nodiscard]] std::string describeShortage(const MemoryRequest& request) const;

    [[nodiscard]] FrameStatistics::Memory queryMemoryUsage() const;

    // What counts against the budget: the engine's own allocations when the driver reports no usage
    [[nodiscard]] static uint64_t budgetedUsage(const FrameStatistics::Memory& memory);

    void createDevice();

    // Those the engine requires and the optional ones the device has
    [[nodiscard]] std::vector<const char*> findEnabledExtensions() const;

    void nameQueues() const;
  };

} // namespace vke

#endif //VKE_LOGICALDEVICE_H
