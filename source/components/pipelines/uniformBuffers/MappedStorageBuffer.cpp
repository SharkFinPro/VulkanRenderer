#include "MappedStorageBuffer.h"
#include "components/logicalDevice/LogicalDevice.h"
#include "components/logicalDevice/MemoryRecovery.h"
#include "utilities/BufferGrowth.h"
#include "utilities/Buffers.h"
#include <stdexcept>
#include <utility>

namespace vke {

  bool MappedStorageBuffer::reserve(const std::shared_ptr<LogicalDevice>& logicalDevice,
                                    const size_t count,
                                    const size_t elementSize,
                                    const size_t minimumCapacity,
                                    const vk::BufferUsageFlags extraUsage)
  {
    if (count <= m_capacity)
    {
      return false;
    }

    const size_t capacity = grownCapacity(m_capacity, count, minimumCapacity);

    release(*logicalDevice);
    allocate(logicalDevice, capacity, elementSize, extraUsage);

    return true;
  }

  void MappedStorageBuffer::release(LogicalDevice& logicalDevice)
  {
    // Retired rather than destroyed, so nothing here depends on which frames could still be using it
    if (m_capacity > 0)
    {
      logicalDevice.retireHandles(std::move(*this));
    }

    // A failed allocation may have left a buffer, which goes before its memory
    m_buffer.clear();
    *this = {};
  }

  size_t MappedStorageBuffer::getCapacity() const
  {
    return m_capacity;
  }

  const vk::DescriptorBufferInfo& MappedStorageBuffer::getBufferInfo() const
  {
    return m_bufferInfo;
  }

  void MappedStorageBuffer::allocate(const std::shared_ptr<LogicalDevice>& logicalDevice,
                                     const size_t capacity,
                                     const size_t elementSize,
                                     const vk::BufferUsageFlags extraUsage)
  {
    const vk::DeviceSize size = capacity * elementSize;

    const vk::BufferUsageFlags usage = vk::BufferUsageFlagBits::eStorageBuffer | extraUsage;
    constexpr auto hostAccess = vk::MemoryPropertyFlagBits::eHostVisible | vk::MemoryPropertyFlagBits::eHostCoherent;

    // Device-local memory the host can write (resizable BAR, unified memory) puts the data where the GPU reads it
    // fastest; otherwise plain host memory. On a device with a small heap of it, one that is full must not make each
    // growth wait for the GPU, so the first attempt gives up at once.
    try
    {
      Buffers::createBuffer(logicalDevice, size, usage, hostAccess | vk::MemoryPropertyFlagBits::eDeviceLocal,
                            m_buffer, m_memory, MemoryRecovery::none);
    }
    catch (const std::runtime_error&)
    {
      Buffers::createBuffer(logicalDevice, size, usage, hostAccess, m_buffer, m_memory);
    }

    m_mapped = m_memory.map();
    m_capacity = capacity;
    m_bufferInfo = vk::DescriptorBufferInfo {
      .buffer = *m_buffer,
      .offset = 0,
      .range = size
    };
  }

} // namespace vke
