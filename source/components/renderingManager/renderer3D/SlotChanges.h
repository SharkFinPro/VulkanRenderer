#ifndef VKE_SLOTCHANGES_H
#define VKE_SLOTCHANGES_H

#include "components/pipelines/implementations/common/PipelineTypes.h"
#include "utilities/TransformHistory.h"
#include <glm/mat4x4.hpp>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <vector>

// Which submission slots of the object table have to be computed again, and which copies of the table are behind them.
// No Vulkan, and no object is read through, so it can be checked headless.

namespace vke {

  // What a slot's entry, key and bounds are computed from
  struct SlotState {
    uint64_t revision = 0; // RenderObject::getRevision
    uint32_t pickId = 0;
    PipelineType pipelineType {};
    bool inScene = false;
    bool hasLevels = false; // Whether there are levels of detail to choose from

    bool operator==(const SlotState&) const = default;
  };

  class SlotChanges {
  public:
    // Starts a frame of count slots. Frames count from 1, so 0 is the watermark of what was never written. A slot past
    // the end is forgotten, so it has changed when it returns.
    void beginFrame(const size_t count)
    {
      ++m_frame;

      if (count != m_states.size())
      {
        noteChange();
      }

      m_states.resize(count);
      m_changedAt.resize(count);
      m_movedAt.resize(count);
    }

    // Whether the slot must be computed again; always says that it must whatever its state. Threads may call it at once
    // for different slots. It leaves noteChange to the caller, once for a range of slots: every slot of a moving scene
    // would otherwise write to the one cache line.
    [[nodiscard]] bool update(const uint32_t slot,
                              const SlotState& state,
                              const bool always)
    {
      if (m_states[slot] == state && !always)
      {
        return false;
      }

      m_states[slot] = state;
      m_changedAt[slot] = m_frame;
      m_movedAt[slot] = m_frame;

      return true;
    }

    // Some slot changed this frame; from any thread
    void noteChange()
    {
      m_lastChange.store(m_frame, std::memory_order_relaxed);
    }

    // The slot's previous model may differ. The copy written this frame counts as behind too: another slot of the same
    // object, ahead of this one, can bring its history to rest, and this one then rests while that copy holds the move.
    void noteMotion(const uint32_t slot)
    {
      m_movedAt[slot] = m_frame + 1;
    }

    // Brings the slot's previous model in a copy last written at writtenAt up to date. history is the object's, model
    // its matrix and sceneFrame the frame its history counts. changed is what update returned. The copy is only written.
    // Returns whether the slot's previous model changed, which the other copies, and this one's next write, lack
    [[nodiscard]] bool writePreviousModel(const uint32_t slot,
                                          const bool changed,
                                          TransformHistory& history,
                                          const glm::mat4& model,
                                          const uint64_t sceneFrame,
                                          const uint64_t writtenAt,
                                          glm::mat4& previous)
    {
      if (changed || !history.rest(sceneFrame))
      {
        noteMotion(slot);
        previous = history.advance(model, sceneFrame);

        return true;
      }

      if (isMotionBehind(slot, writtenAt))
      {
        previous = model;
      }

      return false;
    }

    // Whether a copy last written at writtenAt lacks the slot's entry, or its previous model
    [[nodiscard]] bool isBehind(const uint32_t slot,
                                const uint64_t writtenAt) const
    {
      return m_changedAt[slot] > writtenAt;
    }

    [[nodiscard]] bool isMotionBehind(const uint32_t slot,
                                      const uint64_t writtenAt) const
    {
      return m_movedAt[slot] > writtenAt;
    }

    // Whether any slot, or their number, changed after the frame
    [[nodiscard]] bool changedSince(const uint64_t frame) const
    {
      return m_lastChange.load(std::memory_order_relaxed) > frame;
    }

    [[nodiscard]] uint64_t getFrame() const { return m_frame; }

  private:
    std::vector<SlotState> m_states;
    std::vector<uint64_t> m_changedAt;
    std::vector<uint64_t> m_movedAt;
    std::atomic<uint64_t> m_lastChange { 0 };
    uint64_t m_frame = 0;
  };

} // namespace vke

#endif //VKE_SLOTCHANGES_H
