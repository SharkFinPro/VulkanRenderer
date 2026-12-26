#include "UniformBuffer.h"
#include "components/commandBuffer/CommandBuffer.h"
#include "components/logicalDevice/LogicalDevice.h"
#include "utilities/Buffers.h"
#include <cassert>
#include <cstring>

namespace vke {

  UniformBuffer::UniformBuffer(std::shared_ptr<LogicalDevice> logicalDevice,
                               const vk::DeviceSize bufferSize)
    : DeviceObject(std::move(logicalDevice)), m_bufferSize(bufferSize)
  {
    const auto maxFramesInFlight = m_logicalDevice->getMaxFramesInFlight();

    m_uniformBuffers.reserve(maxFramesInFlight);
    m_uniformBuffersMemory.reserve(maxFramesInFlight);
    m_uniformBuffersMapped.resize(maxFramesInFlight);

    for (size_t i = 0; i < maxFramesInFlight; i++)
    {
      Buffers::createBuffer(m_logicalDevice, m_bufferSize,
                            vk::BufferUsageFlagBits::eUniformBuffer | vk::BufferUsageFlagBits::eStorageBuffer |
                              vk::BufferUsageFlagBits::eTransferDst,
                            vk::MemoryPropertyFlagBits::eHostVisible | vk::MemoryPropertyFlagBits::eHostCoherent,
                            m_uniformBuffers.emplace_back(nullptr),
                            m_uniformBuffersMemory.emplace_back(nullptr));

      m_uniformBuffersMapped[i] = m_uniformBuffersMemory[i].mapMemory(0, m_bufferSize, vk::MemoryMapFlags{});

      m_bufferInfos.push_back({
        .buffer = *m_uniformBuffers[i],
        .offset = 0,
        .range = m_bufferSize
      });
    }
  }

  UniformBuffer::~UniformBuffer()
  {
    if (!m_logicalDevice)
    {
      return;
    }

    // Buffers are declared after the memory they are bound to, so they are destroyed first.
    struct Retired {
      std::vector<vk::raii::DeviceMemory> memory;
      std::vector<vk::raii::Buffer> buffers;
    };

    m_logicalDevice->retireHandles(Retired {
      .memory = std::move(m_uniformBuffersMemory),
      .buffers = std::move(m_uniformBuffers)
    });
  }

  void UniformBuffer::destroyVulkanObjects()
  {
    m_uniformBuffersMapped.clear();
    m_bufferInfos.clear();

    // Buffers before the memory they are bound to
    m_uniformBuffers.clear();
    m_uniformBuffersMemory.clear();
  }

  vk::WriteDescriptorSet UniformBuffer::getDescriptorSet(const uint32_t binding,
                                                         const vk::DescriptorSet dstSet,
                                                         const size_t frame) const
  {
    requireActive("UniformBuffer::getDescriptorSet");

    const vk::WriteDescriptorSet uniformDescriptorSet {
      .dstSet = dstSet,
      .dstBinding = binding,
      .dstArrayElement = 0,
      .descriptorCount = 1,
      .descriptorType = vk::DescriptorType::eUniformBuffer,
      .pBufferInfo = &m_bufferInfos[frame]
    };

    return uniformDescriptorSet;
  }

  void UniformBuffer::update(const uint32_t frame,
                             const void* data) const
  {
    update(frame, data, m_bufferSize);
  }

  void UniformBuffer::update(const uint32_t frame,
                             const void* data,
                             const vk::DeviceSize size) const
  {
    requireActive("UniformBuffer::update");

    assert(size <= m_bufferSize);

    memcpy(m_uniformBuffersMapped[frame], data, size);
  }

  void UniformBuffer::recordUpdate(const CommandBuffer& commandBuffer,
                                   const uint32_t frame,
                                   const void* data) const
  {
    recordUpdate(commandBuffer, frame, data, m_bufferSize);
  }

  void UniformBuffer::recordUpdate(const CommandBuffer& commandBuffer,
                                   const uint32_t frame,
                                   const void* data,
                                   const vk::DeviceSize size) const
  {
    requireActive("UniformBuffer::recordUpdate");

    assert(size % 4 == 0 && size > 0 && size <= 65536 && size <= m_bufferSize &&
           "vkCmdUpdateBuffer needs a multiple of 4 and at most 65536 bytes");

    commandBuffer.updateBuffer(*m_uniformBuffers[frame], 0, size, data);
  }

} // namespace vke