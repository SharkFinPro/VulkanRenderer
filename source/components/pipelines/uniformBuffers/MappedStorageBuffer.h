#ifndef VKE_MAPPEDSTORAGEBUFFER_H
#define VKE_MAPPEDSTORAGEBUFFER_H

#include "components/logicalDevice/PooledMemory.h"
#include <vulkan/vulkan_raii.hpp>
#include <cstddef>
#include <memory>

namespace vke {

  class LogicalDevice;

  // A persistently mapped storage buffer the CPU writes, which only grows (grownCapacity), the one it replaces being
  // retired. Holds nothing until the first reserve of more than 0 elements. A class that owns one per frame in flight
  // replaces only the current frame's, then rewrites that frame's descriptor set before anything uses it.
  class MappedStorageBuffer {
  public:
    // Makes the buffer hold at least count elements. Returns whether it was replaced, in which case the descriptors
    // that name it must be rewritten with getBufferInfo().
    [[nodiscard]] bool reserve(const std::shared_ptr<LogicalDevice>& logicalDevice,
                               size_t count,
                               size_t elementSize,
                               size_t minimumCapacity,
                               vk::BufferUsageFlags extraUsage = {});

    // Retires the buffer, if there is one
    void release(LogicalDevice& logicalDevice);

    // Null when there is no buffer; valid until the next reserve that returns true
    template <typename Element>
    [[nodiscard]] Element* data() const
    {
      return static_cast<Element*>(m_mapped);
    }

    [[nodiscard]] size_t getCapacity() const;

    [[nodiscard]] const vk::DescriptorBufferInfo& getBufferInfo() const;

  private:
    // Memory is declared first so that, on destruction, the buffer goes before the memory bound to it.
    PooledMemory m_memory;
    vk::raii::Buffer m_buffer = nullptr;
    void* m_mapped = nullptr;
    size_t m_capacity = 0;
    vk::DescriptorBufferInfo m_bufferInfo {};

    void allocate(const std::shared_ptr<LogicalDevice>& logicalDevice,
                  size_t capacity,
                  size_t elementSize,
                  vk::BufferUsageFlags extraUsage);
  };

} // namespace vke

#endif //VKE_MAPPEDSTORAGEBUFFER_H
