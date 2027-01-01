#include "ObjectTable.h"
#include "components/logicalDevice/LogicalDevice.h"
#include <utility>

namespace vke {

  ObjectTable::ObjectTable(std::shared_ptr<LogicalDevice> logicalDevice)
    : m_logicalDevice(std::move(logicalDevice)), m_frames(m_logicalDevice->getMaxFramesInFlight())
  {
    for (auto& frame : m_frames)
    {
      // Both replace the nothing there is
      static_cast<void>(frame.objects.reserve(m_logicalDevice, 1, sizeof(ObjectData), s_minimumCapacity));
      static_cast<void>(frame.drawSlots.reserve(m_logicalDevice, 1, sizeof(uint32_t), s_minimumCapacity));
    }
  }

  bool ObjectTable::reserve(const uint32_t frame,
                            const size_t objectCount,
                            const size_t slotCount)
  {
    auto& table = m_frames[frame];

    const bool objectsReplaced =
      table.objects.reserve(m_logicalDevice, objectCount, sizeof(ObjectData), s_minimumCapacity);
    const bool slotsReplaced = table.drawSlots.reserve(m_logicalDevice, slotCount, sizeof(uint32_t), s_minimumCapacity);

    if (objectsReplaced)
    {
      table.entriesWrittenAt = 0;
    }

    if (slotsReplaced)
    {
      ++table.drawSlotsGeneration;
    }

    return objectsReplaced || slotsReplaced;
  }

  bool ObjectTable::reservePrevious(const uint32_t frame,
                                    const size_t objectCount)
  {
    auto& table = m_frames[frame];

    const bool replaced =
      table.previousModels.reserve(m_logicalDevice, objectCount, sizeof(glm::mat4), s_minimumCapacity);

    if (replaced)
    {
      table.previousWrittenAt = 0;
    }

    return replaced;
  }

  void ObjectTable::releasePrevious()
  {
    for (auto& frame : m_frames)
    {
      // Retired rather than destroyed, since a frame in flight may still read it
      frame.previousModels.release(*m_logicalDevice);
      frame.previousWrittenAt = 0;
    }
  }

  glm::mat4* ObjectTable::getPreviousModels(const uint32_t frame) const
  {
    return m_frames[frame].previousModels.data<glm::mat4>();
  }

  const vk::DescriptorBufferInfo& ObjectTable::getPreviousModelsBufferInfo(const uint32_t frame) const
  {
    return m_frames[frame].previousModels.getBufferInfo();
  }

  ObjectData* ObjectTable::getEntries(const uint32_t frame) const
  {
    return m_frames[frame].objects.data<ObjectData>();
  }

  std::span<uint32_t> ObjectTable::getDrawSlots(const uint32_t frame) const
  {
    const MappedStorageBuffer& buffer = m_frames[frame].drawSlots;
    return { buffer.data<uint32_t>(), buffer.getCapacity() };
  }

  const vk::DescriptorBufferInfo& ObjectTable::getBufferInfo(const uint32_t frame) const
  {
    return m_frames[frame].objects.getBufferInfo();
  }

  const vk::DescriptorBufferInfo& ObjectTable::getDrawSlotsBufferInfo(const uint32_t frame) const
  {
    return m_frames[frame].drawSlots.getBufferInfo();
  }

  size_t ObjectTable::getCapacity(const uint32_t frame) const
  {
    return m_frames[frame].objects.getCapacity();
  }

  size_t ObjectTable::getDrawSlotCapacity(const uint32_t frame) const
  {
    return m_frames[frame].drawSlots.getCapacity();
  }

  uint64_t ObjectTable::getDrawSlotsGeneration(const uint32_t frame) const
  {
    return m_frames[frame].drawSlotsGeneration;
  }

  uint64_t ObjectTable::getEntriesWrittenAt(const uint32_t frame) const
  {
    return m_frames[frame].entriesWrittenAt;
  }

  void ObjectTable::setEntriesWrittenAt(const uint32_t frame,
                                        const uint64_t writtenAt)
  {
    m_frames[frame].entriesWrittenAt = writtenAt;
  }

  uint64_t ObjectTable::getPreviousWrittenAt(const uint32_t frame) const
  {
    return m_frames[frame].previousWrittenAt;
  }

  void ObjectTable::setPreviousWrittenAt(const uint32_t frame,
                                         const uint64_t writtenAt)
  {
    m_frames[frame].previousWrittenAt = writtenAt;
  }

} // namespace vke
