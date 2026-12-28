#ifndef VKE_POOLEDMEMORY_H
#define VKE_POOLEDMEMORY_H

#include <vulkan/vulkan_raii.hpp>

namespace vke {

  class DeviceMemoryAllocator;
  struct DeviceMemoryBlock;

  // A range of device memory, given back to the DeviceMemoryAllocator when this is destroyed, after which another
  // resource may get the same bytes. So destroy it only after what is bound to it, and both only once the GPU is done
  // with them: in a struct, declare it before the buffer or image, and clear that before move assigning over a live one.
  class PooledMemory {
  public:
    PooledMemory() = default;

    PooledMemory(DeviceMemoryAllocator& allocator,
                 DeviceMemoryBlock& block,
                 vk::DeviceSize offset,
                 vk::DeviceSize size);

    PooledMemory(PooledMemory&& other) noexcept;

    PooledMemory& operator=(PooledMemory&& other) noexcept;

    PooledMemory(const PooledMemory&) = delete;

    PooledMemory& operator=(const PooledMemory&) = delete;

    ~PooledMemory();

    // The block this range is part of; bind at getOffset(). Only for a range that is held.
    [[nodiscard]] const vk::raii::DeviceMemory& get() const;

    [[nodiscard]] vk::DeviceSize getOffset() const;

    // 0 when nothing is held
    [[nodiscard]] vk::DeviceSize getSize() const;

    // Where the range is mapped; it stays mapped as long as it is held. The memory must be host visible and coherent.
    [[nodiscard]] void* map();

    // Gives the range back now
    void clear();

  private:
    DeviceMemoryAllocator* m_allocator = nullptr;
    DeviceMemoryBlock* m_block = nullptr;
    vk::DeviceSize m_offset = 0;
    vk::DeviceSize m_size = 0;
  };

} // namespace vke

#endif //VKE_POOLEDMEMORY_H
