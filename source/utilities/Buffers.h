#ifndef VKE_BUFFERS_H
#define VKE_BUFFERS_H

#include "components/logicalDevice/MemoryRecovery.h"
#include "components/logicalDevice/PooledMemory.h"
#include <vulkan/vulkan_raii.hpp>
#include <cstdint>
#include <memory>

namespace vke {

  class LogicalDevice;

  namespace Buffers {
    // The memory is a range of the device's memory (LogicalDevice::allocateMemory). Declare it before the buffer in
    // whatever struct holds them. recovery is MemoryRecovery::none for a caller that can do without this buffer.
    // memoryGroup is streamedMemoryGroup's for one that a smaller or a larger one replaces as memory allows, 0 for any
    // other.
    void createBuffer(const std::shared_ptr<LogicalDevice>& logicalDevice,
                      vk::DeviceSize size,
                      vk::BufferUsageFlags usage,
                      vk::MemoryPropertyFlags properties,
                      vk::raii::Buffer& buffer,
                      PooledMemory& bufferMemory,
                      MemoryRecovery recovery = MemoryRecovery::reclaim,
                      uint8_t memoryGroup = 0);

    void copyBuffer(const std::shared_ptr<LogicalDevice>& logicalDevice,
                    const vk::CommandPool& commandPool,
                    vk::Queue queue,
                    vk::Buffer srcBuffer,
                    vk::Buffer dstBuffer,
                    vk::DeviceSize size);

    // Calls operationFunction(void* data) with the memory mapped. A template so a lambda with a large capture never
    // allocates.
    template<typename OperationFunction>
    void doMappedMemoryOperation(PooledMemory& deviceMemory,
                                 OperationFunction&& operationFunction)
    {
      operationFunction(deviceMemory.map());
    }
  }

} // namespace vke


#endif //VKE_BUFFERS_H