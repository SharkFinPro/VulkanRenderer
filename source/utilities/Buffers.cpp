#include "Buffers.h"
#include "MemoryTypes.h"
#include "components/commandBuffer/SingleUseCommandBuffer.h"
#include "components/logicalDevice/DeviceMemoryAllocator.h"
#include "components/logicalDevice/LogicalDevice.h"
#include "components/physicalDevice/PhysicalDevice.h"

namespace vke::Buffers {

  namespace {
    // request holds what the buffer's requirements and usage do not say
    void createBoundBuffer(const std::shared_ptr<LogicalDevice>& logicalDevice,
                           const vk::BufferCreateInfo& bufferInfo,
                           const vk::MemoryPropertyFlags required,
                           const vk::MemoryPropertyFlags preferred,
                           MemoryRequest request,
                           vk::raii::Buffer& buffer,
                           PooledMemory& bufferMemory)
    {
      buffer = logicalDevice->createBuffer(bufferInfo);

      const vk::MemoryRequirements memoryRequirements = buffer.getMemoryRequirements();

      request.size = memoryRequirements.size;
      request.alignment = memoryRequirements.alignment;
      request.memoryType = logicalDevice->getPhysicalDevice()->findMemoryType(memoryRequirements.memoryTypeBits,
                                                                              required, preferred);
      request.deviceAddress = static_cast<bool>(bufferInfo.usage & vk::BufferUsageFlagBits::eShaderDeviceAddress);

      bufferMemory = logicalDevice->allocateMemory(request);

      buffer.bindMemory(*bufferMemory.get(), bufferMemory.getOffset());
    }
  }

  void createBuffer(const std::shared_ptr<LogicalDevice>& logicalDevice,
                    const vk::DeviceSize size,
                    const vk::BufferUsageFlags usage,
                    const vk::MemoryPropertyFlags properties,
                    vk::raii::Buffer& buffer,
                    PooledMemory& bufferMemory,
                    const MemoryRecovery recovery,
                    const uint8_t memoryGroup)
  {
    const vk::BufferCreateInfo bufferInfo {
      .size = size,
      .usage = usage,
      .sharingMode = vk::SharingMode::eExclusive
    };

    createBoundBuffer(logicalDevice, bufferInfo, properties, {}, { .group = memoryGroup, .recovery = recovery },
                      buffer, bufferMemory);
  }

  void createReadbackBuffer(const std::shared_ptr<LogicalDevice>& logicalDevice,
                            const vk::DeviceSize size,
                            vk::raii::Buffer& buffer,
                            PooledMemory& bufferMemory)
  {
    const vk::BufferCreateInfo bufferInfo {
      .size = size,
      .usage = vk::BufferUsageFlagBits::eTransferDst,
      .sharingMode = vk::SharingMode::eExclusive
    };

    createBoundBuffer(logicalDevice, bufferInfo, s_readbackRequiredMemory, s_readbackPreferredMemory, {}, buffer,
                      bufferMemory);
  }

  void copyBuffer(const std::shared_ptr<LogicalDevice>& logicalDevice,
                  const vk::CommandPool& commandPool,
                  const vk::Queue queue,
                  vk::Buffer srcBuffer,
                  vk::Buffer dstBuffer,
                  const vk::DeviceSize size)
  {
    const auto commandBuffer = SingleUseCommandBuffer(logicalDevice, commandPool, queue);

    commandBuffer.record([&commandBuffer, &srcBuffer, &dstBuffer, size] {
      const vk::BufferCopy copyRegion {
        .size = size
      };

      commandBuffer.copyBuffer(
        srcBuffer,
        dstBuffer,
        { copyRegion }
      );
    });
  }

} // namespace vke::Buffers