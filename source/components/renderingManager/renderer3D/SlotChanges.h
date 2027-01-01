#ifndef VKE_SLOTCHANGES_H
#define VKE_SLOTCHANGES_H

#include "components/pipelines/implementations/common/PipelineTypes.h"
#include "utilities/Bounds.h"
#include "utilities/ChangeMarks.h"
#include "utilities/TransformHistory.h"
#include <glm/mat4x4.hpp>
#include <algorithm>
#include <atomic>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <span>
#include <utility>
#include <vector>

// Which submission slots of the object table have to be computed again, and which copies of the table are behind them.
// No Vulkan, and no object is read through, so it can be checked headless.

namespace vke {

  // What a slot's entry, key, bounds and texels (SlotDemand.h) are computed from
  struct SlotState {
    uint64_t revision = 0; // RenderObject::getRevision
    uint32_t pickId = 0;
    PipelineType pipelineType {};
    bool inScene = false;
    bool hasLevels = false; // Whether there are levels of detail to choose from

    bool operator==(const SlotState&) const = default;
  };

  // What the lists kept between frames hold of a slot: the cut-out list and the sorted shadow candidates
  struct SlotContent {
    // Compared only
    const void* object = nullptr;
    const void* model = nullptr;
    const void* material = nullptr;
    uint32_t variant = 0;
    float alphaCutoff = 0.0f;
    bool cullsBack = false;
    bool inScene = false;

    bool operator==(const SlotContent&) const = default;
  };

  // Whether a slot's box is another than before; a NaN always is
  [[nodiscard]] inline bool isAnotherBox(const AABB& before,
                                         const AABB& after)
  {
    return before.min != after.min || before.max != after.max;
  }

  class SlotChanges {
  public:
    // Starts a frame of count slots. Frames count from 1, so 0 is the watermark of what was never written. A slot past
    // the end is forgotten, so it has changed when it returns.
    void beginFrame(const size_t count)
    {
      ++m_frame;

      m_states.resize(count);
      m_changedAt.resize(count);
      m_movedAt.resize(count);
      m_contents.resize(count);

      m_marks.resize(count);
      m_takenBits.resize(ChangeMarks::wordsFor(count));

      if (count > m_taken.capacity())
      {
        m_taken.reserve(std::max(count, m_taken.capacity() * 2));
      }

      // Last, so that a frame that threw above does this again
      if (count != m_count)
      {
        for (size_t slot = m_count; slot < count; ++slot)
        {
          m_marks.mark(slot);
        }

        m_count = count;
        noteMarked();
      }
    }

    // Whether the slot must be computed again; always says that it must whatever its state. Threads may call it at once
    // for different slots. It leaves markSlot and noteMarked to the caller, who knows whether what the lists hold changed.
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

    // Whether the slot's state is another than the one update was last given
    [[nodiscard]] bool differs(const uint32_t slot,
                               const SlotState& state) const
    {
      return m_states[slot] != state;
    }

    [[nodiscard]] bool isInScene(const uint32_t slot) const { return m_states[slot].inScene; }

    // For a slot computed again: whether the lists hold something else of it now. Threads may call it at once for
    // different slots.
    [[nodiscard]] bool replaceContent(const uint32_t slot,
                                      const SlotContent& content)
    {
      if (m_contents[slot] == content)
      {
        return false;
      }

      m_contents[slot] = content;

      return true;
    }

    // The slot's content, or its level of detail, changed this frame. From any thread, and followed by noteMarked.
    void markSlot(const uint32_t slot)
    {
      m_marks.mark(slot);
    }

    void noteMarked()
    {
      // Written once a frame, or every slot that changed would write to the one cache line
      if (m_lastChange.load(std::memory_order_relaxed) != m_frame)
      {
        m_lastChange.store(m_frame, std::memory_order_relaxed);
      }
    }

    // Any slot may have changed, so whatever is kept is made from nothing
    void noteChange()
    {
      m_allMarked = true;
      noteMarked();
    }

    // Takes the slots marked since the last take, for what was brought up to date then (getTakenSince) to go through
    // them alone. Once a frame, after every mark of it.
    void take() noexcept
    {
      m_taken.clear();

      for (size_t word = 0; word < m_takenBits.size(); ++word)
      {
        uint64_t bits = m_marks.takeWord(word);
        m_takenBits[word] = bits;

        for (; bits != 0; bits &= bits - 1)
        {
          m_taken.push_back(static_cast<uint32_t>(word * ChangeMarks::s_wordBits + std::countr_zero(bits)));
        }
      }

      m_takenAll = std::exchange(m_allMarked, false);
      m_takenSince = std::exchange(m_takenAt, m_frame);
    }

    // The slots take took, ascending
    [[nodiscard]] std::span<const uint32_t> getTaken() const { return m_taken; }

    // For a slot below getCount
    [[nodiscard]] bool isTaken(const uint32_t slot) const
    {
      return (m_takenBits[slot / ChangeMarks::s_wordBits] >> (slot % ChangeMarks::s_wordBits) & 1) != 0;
    }

    // The frame of the take before the last one: the taken slots are all that changed since then
    [[nodiscard]] uint64_t getTakenSince() const { return m_takenSince; }

    // Whether more than the taken slots may have changed
    [[nodiscard]] bool isAllTaken() const { return m_takenAll; }

    [[nodiscard]] size_t getCount() const { return m_count; }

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

    // Whether noteMarked or noteChange was called, or the number of slots changed, after the frame
    [[nodiscard]] bool changedSince(const uint64_t frame) const
    {
      return m_lastChange.load(std::memory_order_relaxed) > frame;
    }

    [[nodiscard]] uint64_t getFrame() const { return m_frame; }

  private:
    std::vector<SlotState> m_states;
    std::vector<uint64_t> m_changedAt;
    std::vector<uint64_t> m_movedAt;
    std::vector<SlotContent> m_contents;
    std::atomic<uint64_t> m_lastChange { 0 };
    uint64_t m_frame = 0;
    size_t m_count = 0;

    // The slots marked since the last take, and those it took, as a list and as bits
    ChangeMarks m_marks;
    std::vector<uint32_t> m_taken;
    std::vector<uint64_t> m_takenBits;
    bool m_allMarked = false;
    bool m_takenAll = false;
    uint64_t m_takenAt = 0; // The frame of the last take
    uint64_t m_takenSince = 0;
  };

} // namespace vke

#endif //VKE_SLOTCHANGES_H
