#ifndef VKE_DEVICEMEMORYALLOCATOR_H
#define VKE_DEVICEMEMORYALLOCATOR_H

#include "MemoryRecovery.h"
#include "MemorySuballocator.h"
#include "PooledMemory.h"
#include <vulkan/vulkan_raii.hpp>
#include <compare>
#include <cstdint>
#include <map>
#include <memory>
#include <mutex>
#include <vector>

namespace vke {

  struct MemoryRequest {
    vk::DeviceSize size = 0;
    vk::DeviceSize alignment = 1;
    uint32_t memoryType = 0;
    // The buffer has eShaderDeviceAddress usage
    bool deviceAddress = false;
    // A buffer or a linearly tiled image
    bool linear = true;
    // imageMemoryGroup of an optimally tiled image, streamedMemoryGroup of a buffer that is replaced by smaller ones
    uint8_t group = 0;
    // Set when the image gets an allocation of its own (needsDedicatedImageMemory)
    vk::Image dedicatedImage = nullptr;
    // Used by LogicalDevice::allocateMemory
    MemoryRecovery recovery = MemoryRecovery::reclaim;
  };

  struct MemoryStatistics {
    uint64_t usedBytes = 0;
    uint64_t reservedBytes = 0;
    // The part of reservedBytes in device-local heaps
    uint64_t deviceLocalReservedBytes = 0;
    // What is free in the shared blocks of streamed resources, for the next of them
    uint64_t streamedSpareBytes = 0;
    uint32_t allocationCount = 0;
    // The device's maxMemoryAllocationCount
    uint32_t maxAllocationCount = 0;
  };

  // Whether the driver ran out of device memory, host memory or allocations
  [[nodiscard]] bool isOutOfMemory(const vk::SystemError& error);

  // Blocks of one kind serve each other's requests. Buffers and optimally tiled images never share a block, so
  // bufferImageGranularity does not apply.
  struct MemoryBlockKind {
    uint32_t memoryType = 0;
    bool deviceAddress = false;
    bool linear = true;
    // MemoryRequest::group
    uint8_t group = 0;

    auto operator<=>(const MemoryBlockKind&) const = default;
  };

  // One vkAllocateMemory: a block shared by many ranges, or the dedicated allocation of one
  struct DeviceMemoryBlock {
    vk::raii::DeviceMemory memory = nullptr;
    MemorySuballocator ranges;
    MemoryBlockKind kind;
    bool dedicated = false;
    // The whole block, mapped by the first range that asks and kept mapped
    void* mapped = nullptr;
  };

  // The engine's device memory: resources take ranges of few large blocks, so their count stays far below
  // maxMemoryAllocationCount. Safe to use from any thread.
  class DeviceMemoryAllocator {
  public:
    // The device must outlive the allocator, or shutdown() be called before the device goes
    DeviceMemoryAllocator(const vk::raii::Device& device,
                          const vk::PhysicalDeviceMemoryProperties& memoryProperties,
                          vk::DeviceSize maxAllocationSize,
                          uint32_t maxAllocationCount);

    [[nodiscard]] PooledMemory allocate(const MemoryRequest& request);

    // For PooledMemory
    void free(DeviceMemoryBlock& block,
              vk::DeviceSize offset) noexcept;

    // For PooledMemory: the start of the block's mapping
    [[nodiscard]] void* map(DeviceMemoryBlock& block);

    // Frees every empty block, and returns the bytes of them
    uint64_t trim();

    // Frees all device memory; every range should have been returned. Nothing may be allocated afterwards.
    void shutdown();

    [[nodiscard]] MemoryStatistics getStatistics() const;

  private:
    using Blocks = std::vector<std::unique_ptr<DeviceMemoryBlock>>;

    const vk::raii::Device& m_device;
    vk::PhysicalDeviceMemoryProperties m_memoryProperties;
    vk::DeviceSize m_maxAllocationSize;

    mutable std::mutex m_mutex;
    std::map<MemoryBlockKind, Blocks> m_sharedBlocks;
    Blocks m_dedicatedBlocks;
    MemoryStatistics m_statistics;
    uint64_t m_idleBytes = 0;

    [[nodiscard]] uint64_t maxBlockSize(uint32_t memoryType) const;

    [[nodiscard]] PooledMemory allocateDedicated(const MemoryRequest& request);

    // An empty PooledMemory when no block of the kind has room
    [[nodiscard]] PooledMemory allocateFromBlocks(const MemoryBlockKind& kind,
                                                  const MemoryRequest& request);

    [[nodiscard]] PooledMemory allocateFromNewBlock(const MemoryBlockKind& kind,
                                                    const MemoryRequest& request);

    // A block of blockSize, or of a smaller size that holds the request when the driver refuses that
    [[nodiscard]] std::unique_ptr<DeviceMemoryBlock> createBlock(const MemoryBlockKind& kind,
                                                                 uint64_t blockSize,
                                                                 uint64_t size);

    // Takes a block that is about to be freed out of the counts; the lock is held
    void uncountBlock(const DeviceMemoryBlock& block) noexcept;

    [[nodiscard]] bool isDeviceLocal(uint32_t memoryType) const noexcept;

    // Frees the empty blocks and tries once more when the driver is out of memory or allocations
    [[nodiscard]] vk::raii::DeviceMemory allocateDeviceMemory(const vk::MemoryAllocateInfo& allocateInfo);

    // Counts bytes that became free in the block or are no longer: only in those of streamed resources; the lock is held
    void countSpare(const DeviceMemoryBlock& block,
                    int64_t bytes) noexcept;

    // Takes the range and counts it; the lock is held
    [[nodiscard]] PooledMemory takeRange(DeviceMemoryBlock& block,
                                         const MemoryRequest& request);

    // Adds the block and takes its first range, or adds nothing when that throws; the lock is held
    [[nodiscard]] PooledMemory takeFromNew(Blocks& blocks,
                                           std::unique_ptr<DeviceMemoryBlock> block,
                                           const MemoryRequest& request);

    // Adds the block to the list and the counts; the lock is held
    DeviceMemoryBlock& addBlock(Blocks& blocks,
                                std::unique_ptr<DeviceMemoryBlock> block);

    // Removes the block from the list and the counts, for the caller to free outside the lock
    [[nodiscard]] std::unique_ptr<DeviceMemoryBlock> removeBlock(Blocks& blocks,
                                                                 const DeviceMemoryBlock& block) noexcept;

    // Keeps a block that has just emptied, or returns it or a smaller empty one to be freed; the lock is held
    [[nodiscard]] std::unique_ptr<DeviceMemoryBlock> keepOrRemove(DeviceMemoryBlock& block) noexcept;
  };

} // namespace vke

#endif //VKE_DEVICEMEMORYALLOCATOR_H
