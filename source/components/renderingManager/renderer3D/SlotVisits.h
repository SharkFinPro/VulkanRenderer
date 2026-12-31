#ifndef VKE_SLOTVISITS_H
#define VKE_SLOTVISITS_H

#include "utilities/ChangeMarks.h"
#include "utilities/TransformHistory.h"
#include <algorithm>
#include <atomic>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <utility>
#include <vector>

// Which submission slots a write of the object table has to visit, so that the slots of a retained batch that did not
// change cost nothing. No Vulkan, and no object is read through, so it can be checked headless.

namespace vke {

  // What of a write of the object table decides which slots it visits
  struct SlotFrame {
    uint32_t slots = 0;
    // The leading slots, the retained batches' (SubmittedObjects::getKeptCount), and how often those were rebuilt
    uint32_t kept = 0;
    uint64_t rebuilds = 0;
    // Another value whenever any object may have gained or lost levels of detail to choose from
    uint64_t levels = 0;
    // Counts the frames, rendered or not
    uint64_t sceneFrame = 0;
    // Which copy of the table is written, and whether it holds nothing yet
    uint32_t copy = 0;
    bool newCopy = false;
    // Whether an object is behind more than one slot
    bool duplicates = false;
    // Whether previous models are written
    bool velocity = false;
  };

  // A write visits every slot after the kept ones, and of the kept ones those whose object marked itself and those a
  // visit asked for again (finishSlot). It visits them all when the kept ones are not the last write's, or anything that
  // no object marks may differ.
  class SlotVisits {
  public:
    void begin(const SlotFrame& frame)
    {
      const bool rebuilt = frame.rebuilds != m_last.rebuilds || frame.kept != m_last.kept;
      const bool failed = m_unfinished;
      const bool all = failed || rebuilt || frame.duplicates || frame.levels != m_last.levels || frame.newCopy;

      m_frame = frame;
      // Across a gap in the frames with previous models no slot shows motion, visited or not, and one not visited has its
      // own matrix as its previous one already. Once none are written they are released, which makes the copies new.
      m_keepsHistories = frame.velocity && m_velocityFrame + 1 == frame.sceneFrame;
      m_tracks = rebuilt;
      m_epoch = rebuilt ? Revision {}.get() : m_keptEpoch;
      m_unfinished = true;

      resize(rebuilt);

      // The other copies may lack what a slot was given before it was a kept one, or by a write that failed
      if (failed || rebuilt)
      {
        for (ChangeMarks& pending : m_pending)
        {
          pending.markAll();
        }
      }

      collect(all);
    }

    // Before begin, whether the last write did not reach commit
    [[nodiscard]] bool isUnfinished() const { return m_unfinished; }

    [[nodiscard]] uint32_t getCount() const
    {
      return static_cast<uint32_t>(m_list.size()) + m_frame.slots - m_first;
    }

    // The slots to visit, ascending, for indices below getCount
    [[nodiscard]] uint32_t getSlot(const uint32_t index) const
    {
      const auto listed = static_cast<uint32_t>(m_list.size());

      return index < listed ? m_list[index] : m_first + (index - listed);
    }

    // Before the history of a visited object is advanced or rested: an object of the kept slots that was not visited was
    // submitted and at rest in every frame since it was, which its history is told here.
    void keepHistory(const MarkedRevision& revision,
                     TransformHistory& history) const
    {
      if (m_keepsHistories && revision.isTracked(m_keptEpoch))
      {
        history.restUntil(m_frame.sceneFrame - 1);
      }
    }

    // Last for a visited slot, from any thread for different slots. changed leaves the other copies behind, which are to
    // visit it too; again is for what this copy has to visit in its next write as well, as a moving or scrolling object.
    void finishSlot(const uint32_t slot,
                    const MarkedRevision& revision,
                    const bool changed,
                    const bool again)
    {
      // Every write visits the slots after the kept ones
      if (slot >= m_frame.kept)
      {
        return;
      }

      if (m_tracks)
      {
        revision.track(m_marks, slot, m_epoch);
      }

      if (!changed && !again)
      {
        return;
      }

      for (uint32_t copy = 0; copy < m_pending.size(); ++copy)
      {
        if (again || copy != m_frame.copy)
        {
          m_pending[copy].mark(slot);
        }
      }
    }

    // Once every slot is written. A write that does not get here has taken marks it did not act on, so the next one
    // visits every slot and leaves every copy to do the same.
    void commit()
    {
      m_last = m_frame;
      m_velocityFrame = m_frame.velocity ? m_frame.sceneFrame : 0;
      m_keptEpoch = m_epoch;
      m_unfinished = false;
    }

  private:
    void resize(const bool rebuilt)
    {
      // A copy first seen here is new, so it needs no marks of before
      if (m_frame.copy >= m_pending.size())
      {
        m_pending.resize(m_frame.copy + 1);
      }

      for (ChangeMarks& pending : m_pending)
      {
        pending.resize(m_frame.kept);
      }

      if (rebuilt)
      {
        // Others rather than larger ones, as an object that is no longer kept may mark at any time. The kept objects are
        // told of them by this write, which visits them all.
        if (m_frame.kept > m_marks->size())
        {
          auto marks = std::make_shared<ChangeMarks>();
          marks->resize(std::max<size_t>(m_frame.kept, m_marks->size() * 2));
          m_marks = std::move(marks);
        }

        m_list.reserve(m_frame.kept);
      }
    }

    // Takes the marks whether or not they are needed, as visiting all covers them
    void collect(const bool all)
    {
      m_list.clear();
      m_first = all ? 0 : m_frame.kept;

      for (size_t word = 0; word < ChangeMarks::wordsFor(m_frame.kept); ++word)
      {
        uint64_t bits = m_marks->takeWord(word) | m_pending[m_frame.copy].takeWord(word);

        for (; !all && bits != 0; bits &= bits - 1)
        {
          const auto slot = static_cast<uint32_t>(word * ChangeMarks::s_wordBits + std::countr_zero(bits));

          // An object of a larger batch before may still mark past the end
          if (slot < m_frame.kept)
          {
            m_list.push_back(slot);
          }
        }
      }
    }

    // The objects of the kept slots mark their slot here; at least as many as those slots
    std::shared_ptr<ChangeMarks> m_marks = std::make_shared<ChangeMarks>();
    // By copy of the table, the slots its next write has to visit
    std::vector<ChangeMarks> m_pending;

    // The kept slots to visit, followed by those from m_first on
    std::vector<uint32_t> m_list;
    uint32_t m_first = 0;

    SlotFrame m_frame;
    SlotFrame m_last; // The last write that was committed
    uint64_t m_velocityFrame = 0; // The scene frame of that write, or 0 when it wrote no previous models
    // Names the set of kept slots this write tells the objects of, and the one the last write did (Revision.h)
    uint64_t m_epoch = 0;
    uint64_t m_keptEpoch = 0;
    bool m_keepsHistories = false;
    bool m_tracks = false;
    bool m_unfinished = false;
  };

  // The squared scale by which each slot's level of detail is chosen, negative for a slot with none, and how many slots
  // have one
  class LevelScales {
  public:
    void resize(const size_t count)
    {
      for (size_t slot = count; slot < m_scales.size(); ++slot)
      {
        set(static_cast<uint32_t>(slot), -1.0f);
      }

      m_scales.resize(count, -1.0f);
    }

    // From any threads for different slots
    void set(const uint32_t slot,
             const float scale)
    {
      const bool had = m_scales[slot] >= 0.0f;
      m_scales[slot] = scale;

      if (had != (scale >= 0.0f))
      {
        // Unsigned arithmetic wraps, so adding the largest value takes one away
        m_count.fetch_add(had ? ~0u : 1u, std::memory_order_relaxed);
      }
    }

    [[nodiscard]] float get(const uint32_t slot) const { return m_scales[slot]; }

    [[nodiscard]] uint32_t getCount() const { return m_count.load(std::memory_order_relaxed); }

  private:
    std::vector<float> m_scales;
    std::atomic<uint32_t> m_count { 0 };
  };

} // namespace vke

#endif //VKE_SLOTVISITS_H
