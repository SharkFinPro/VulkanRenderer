#include "SecondaryCommandBuffer.h"
#include "components/logicalDevice/LogicalDevice.h"
#include "components/physicalDevice/PhysicalDevice.h"
#include <cstdint>
#include <utility>

namespace vke {

  SecondaryCommandBuffer::SecondaryCommandBuffer(const std::shared_ptr<LogicalDevice>& logicalDevice,
                                                 const std::string_view debugName)
  {
    const uint32_t frames = logicalDevice->getMaxFramesInFlight();

    const vk::CommandPoolCreateInfo poolInfo {
      .flags = vk::CommandPoolCreateFlagBits::eTransient,
      .queueFamilyIndex = logicalDevice->getPhysicalDevice()->getQueueFamilies().graphicsFamily.value()
    };

    m_commandPools.reserve(frames);
    m_commandBuffers.reserve(frames);

    for (uint32_t frame = 0; frame < frames; ++frame)
    {
      m_commandPools.push_back(logicalDevice->createCommandPool(poolInfo));

      std::vector<vk::raii::CommandBuffer> allocated;
      logicalDevice->allocateCommandBuffers({
        .commandPool = *m_commandPools.back(),
        .level = vk::CommandBufferLevel::eSecondary,
        .commandBufferCount = 1
      }, allocated);

      m_commandBuffers.push_back(std::move(allocated.front()));
    }

    setDebugNames(*logicalDevice, debugName);
  }

  SecondaryCommandBuffer::~SecondaryCommandBuffer()
  {
    // Before the pools they are from, which go before the base class's members
    m_commandBuffers.clear();
  }

  SpanList* SecondaryCommandBuffer::getSpanList() const
  {
    return &m_spans;
  }

  void SecondaryCommandBuffer::beginRecording() const
  {
    m_spans.clear();

    m_commandPools[m_currentFrame].reset();

    // Executed outside render passes, so there is nothing to inherit
    const vk::CommandBufferInheritanceInfo inheritanceInfo {};

    const vk::CommandBufferBeginInfo beginInfo {
      .flags = vk::CommandBufferUsageFlagBits::eOneTimeSubmit,
      .pInheritanceInfo = &inheritanceInfo
    };

    m_commandBuffers[m_currentFrame].begin(beginInfo);
  }

  void SecondaryCommandBuffer::reportCommandCounts() const
  {}

} // namespace vke
