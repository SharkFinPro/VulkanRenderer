#include "DeferredDestructionQueue.h"
#include <algorithm>
#include <iterator>
#include <utility>

namespace vke {

  void DeferredDestructionQueue::push(std::shared_ptr<void> resource)
  {
    push(std::move(resource), m_currentFrame);
  }

  void DeferredDestructionQueue::pushFromPreviousFrame(std::shared_ptr<void> resource)
  {
    push(std::move(resource), m_currentFrame > 0 ? m_currentFrame - 1 : 0);
  }

  void DeferredDestructionQueue::push(std::shared_ptr<void> resource,
                                      const uint64_t lastFrame)
  {
    if (!resource)
    {
      return;
    }

    m_entries.push_back({ lastFrame, std::move(resource) });
  }

  void DeferredDestructionQueue::beginFrame(const uint64_t frameNumber,
                                            const uint64_t lastCompletedFrame)
  {
    m_currentFrame = frameNumber;

    destroyCompleted(lastCompletedFrame);
  }

  size_t DeferredDestructionQueue::destroyCompleted(const uint64_t lastCompletedFrame)
  {
    // A destructor can retire its own members, which appends to m_entries, so the expired entries are moved
    // out before any of them is destroyed.
    std::vector<Entry> expired;

    const auto firstExpired = std::stable_partition(m_entries.begin(), m_entries.end(), [lastCompletedFrame](const Entry& entry) {
      return entry.frameNumber > lastCompletedFrame;
    });

    expired.assign(std::make_move_iterator(firstExpired), std::make_move_iterator(m_entries.end()));
    m_entries.erase(firstExpired, m_entries.end());

    return expired.size();
  }

  void DeferredDestructionQueue::destroyAll()
  {
    while (!m_entries.empty())
    {
      std::vector<Entry> entries;
      entries.swap(m_entries);
    }
  }

  bool DeferredDestructionQueue::empty() const
  {
    return m_entries.empty();
  }

} // namespace vke
