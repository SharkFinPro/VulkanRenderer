#ifndef VKE_TRACEDINPUTS_H
#define VKE_TRACEDINPUTS_H

#include "components/renderingManager/ViewMask.h"
#include "utilities/ChangeMarks.h"
#include <atomic>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <span>
#include <utility>
#include <vector>

// What the ray tracer is told of the traced objects: each one's TLAS instance mask and alpha cutoff, and which of them
// differ from the version before. No Vulkan, and no object is read through, so it can be checked headless.

namespace vke {

  class TracedInputs {
  public:
    // What of a frame's submissions and view classes decides them
    struct Frame {
      // By submission slot, the slot's index in the traced list, past its end for none
      std::span<const uint32_t> tracedIndices;
      // Of the traced list
      std::span<const ViewMask> viewMasks;
      // The leading traced objects, the retained batches', whose masks change only with a rebuild or when widened
      uint32_t keptTraced = 0;
      uint64_t rebuilds = 0;
      // Another value whenever the view classes answer differently (RayViewClasses::getAnswerRevision)
      uint64_t classes = 0;
      // Whether a later submission widened one of the kept masks (SubmittedObjects::hasWidenedKeptViews)
      bool widened = false;
    };

    // Before the slots of a write of the object table are noted. Another count shifts the traced indices.
    void beginWrite(const size_t slots)
    {
      if (slots != m_changedSlots.size())
      {
        m_shifted.store(true, std::memory_order_relaxed);
      }

      m_changedSlots.resize(slots);
      m_scrolledSlots.resize(slots);
    }

    // A slot whose traced data may differ; shifted when it joined or left the traced list, which moves the indices after
    // it. From any thread, as noteScrolled.
    void noteChanged(const uint32_t slot,
                     const bool shifted) noexcept
    {
      m_changedSlots.mark(slot);

      if (shifted)
      {
        m_shifted.store(true, std::memory_order_relaxed);
      }
    }

    // A slot of which only the texture scrolled
    void noteScrolled(const uint32_t slot) noexcept { m_scrolledSlots.mark(slot); }

    // Brings the masks and cutoffs up to date with what was noted since the last call. maskOf(viewMask) is the instance
    // mask of a traced object with that view mask, cutoffOf(index) the alpha a traced object is cut out below. The
    // version goes up when anything differs, and the lists then say what; otherwise both stay.
    template <typename MaskOf, typename CutoffOf>
    void update(const Frame& frame,
                MaskOf&& maskOf,
                CutoffOf&& cutoffOf)
    {
      const size_t count = frame.viewMasks.size();
      const bool shifted = m_shifted.exchange(false, std::memory_order_relaxed);
      // One that threw took marks it did not act on
      const bool whole = std::exchange(m_unfinished, true) || shifted || count != m_masks.size();
      // Every one is walked before the flags are replaced
      const bool allMasks = whole || frame.classes != m_classes || frame.rebuilds != m_rebuilds || frame.widened ||
                            m_hadWidened;

      m_masks.resize(count);
      m_cutoffs.resize(count);
      m_nextChanged.clear();
      m_nextScrolled.clear();

      takeMarks(frame.tracedIndices, cutoffOf);

      for (size_t i = 0; whole && i < count; ++i)
      {
        m_cutoffs[i] = cutoffOf(i);
      }

      updateMasks(allMasks ? 0 : frame.keptTraced, frame.viewMasks, maskOf);
      publish(whole);

      m_classes = frame.classes;
      m_rebuilds = frame.rebuilds;
      m_hadWidened = frame.widened;
      m_unfinished = false;
    }

    [[nodiscard]] std::span<const uint32_t> getInstanceMasks() const { return m_masks; }
    [[nodiscard]] std::span<const float> getAlphaCutoffs() const { return m_cutoffs; }

    [[nodiscard]] uint64_t getVersion() const { return m_version; }
    // Whether any traced object may differ from the version before; otherwise those listed do
    [[nodiscard]] bool isWhole() const { return m_whole; }
    [[nodiscard]] std::span<const uint32_t> getChanged() const { return m_changed; }
    [[nodiscard]] std::span<const uint32_t> getScrolled() const { return m_scrolled; }

  private:
    template <typename CutoffOf>
    void takeMarks(const std::span<const uint32_t> tracedIndices,
                   CutoffOf& cutoffOf)
    {
      for (size_t word = 0; word < ChangeMarks::wordsFor(m_changedSlots.size()); ++word)
      {
        const uint64_t changed = m_changedSlots.takeWord(word);
        const uint64_t scrolled = m_scrolledSlots.takeWord(word) & ~changed;

        forEachTraced(word, changed, tracedIndices, [&](const uint32_t index) {
          m_cutoffs[index] = cutoffOf(index);
          m_nextChanged.push_back(index);
        });

        forEachTraced(word, scrolled, tracedIndices, [&](const uint32_t index) { m_nextScrolled.push_back(index); });
      }
    }

    template <typename F>
    void forEachTraced(const size_t word,
                       uint64_t bits,
                       const std::span<const uint32_t> tracedIndices,
                       F&& call) const
    {
      for (; bits != 0; bits &= bits - 1)
      {
        const size_t slot = word * ChangeMarks::s_wordBits + static_cast<size_t>(std::countr_zero(bits));

        if (slot < tracedIndices.size() && tracedIndices[slot] < m_masks.size())
        {
          call(tracedIndices[slot]);
        }
      }
    }

    template <typename MaskOf>
    void updateMasks(const size_t first,
                     const std::span<const ViewMask> viewMasks,
                     MaskOf& maskOf)
    {
      for (size_t i = first; i < viewMasks.size(); ++i)
      {
        const uint32_t mask = maskOf(viewMasks[i]);

        if (m_masks[i] != mask)
        {
          m_masks[i] = mask;
          m_nextChanged.push_back(static_cast<uint32_t>(i));
        }
      }
    }

    // A new version, unless nothing differs
    void publish(const bool whole)
    {
      if (!whole && m_nextChanged.empty() && m_nextScrolled.empty())
      {
        return;
      }

      if (whole)
      {
        m_nextChanged.clear();
        m_nextScrolled.clear();
      }

      m_changed.swap(m_nextChanged);
      m_scrolled.swap(m_nextScrolled);
      m_whole = whole;
      ++m_version;
    }

    // By slot, until taken
    ChangeMarks m_changedSlots;
    ChangeMarks m_scrolledSlots;
    std::atomic<bool> m_shifted { true };

    std::vector<uint32_t> m_masks;
    std::vector<float> m_cutoffs;

    // What differs between the version before and this one, and the next ones being collected
    std::vector<uint32_t> m_changed;
    std::vector<uint32_t> m_scrolled;
    std::vector<uint32_t> m_nextChanged;
    std::vector<uint32_t> m_nextScrolled;
    uint64_t m_version = 0;
    bool m_whole = true;

    uint64_t m_classes = 0;
    uint64_t m_rebuilds = 0;
    bool m_hadWidened = false;
    bool m_unfinished = false;
  };

} // namespace vke

#endif //VKE_TRACEDINPUTS_H
