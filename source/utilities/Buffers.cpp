#include "Buffers.h"
#include "components/commandBuffer/SingleUseCommandBuffer.h"
#include "components/logicalDevice/LogicalDevice.h"
#include "components/physicalDevice/PhysicalDevice.h"

namespace vke::Buffers {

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

    buffer = logicalDevice->createBuffer(bufferInfo);

    const vk::MemoryRequirements memoryRequirements = buffer.getMemoryRequirements();

    bufferMemory = logicalDevice->allocateMemory({
      .size = memoryRequirements.size,
      .alignment = memoryRequirements.alignment,
      .memoryType = logicalDevice->getPhysicalDevice()->findMemoryType(memoryRequirements.memoryTypeBits, properties),
      .deviceAddress = static_cast<bool>(usage & vk::BufferUsageFlagBits::eShaderDeviceAddress),
      .group = memoryGroup,
      .recovery = recovery
    });

    buffer.bindMemory(*bufferMemory.get(), bufferMemory.getOffset());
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