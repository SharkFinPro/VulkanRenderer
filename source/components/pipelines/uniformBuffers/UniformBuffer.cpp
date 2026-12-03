#include "UniformBuffer.h"
#include "components/logicalDevice/LogicalDevice.h"
#include "utilities/Buffers.h"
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
                            vk::BufferUsageFlagBits::eUniformBuffer | vk::BufferUsageFlagBits::eStorageBuffer,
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
    requireActive("UniformBuffer::update");

    memcpy(m_uniformBuffersMapped[frame], data, m_bufferSize);
  }

} // namespace vke