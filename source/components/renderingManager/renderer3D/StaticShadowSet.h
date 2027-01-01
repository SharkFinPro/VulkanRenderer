#ifndef VKE_STATICSHADOWSET_H
#define VKE_STATICSHADOWSET_H

#include <glm/mat3x3.hpp>
#include <glm/mat4x4.hpp>
#include <glm/matrix.hpp>
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <unordered_map>
#include <utility>
#include <vector>

// Which traced objects are still enough to share one shadow BLAS in world space, so that shadow rays do not walk many
// overlapping instances. No Vulkan, so it can be checked headless.

namespace vke {

  class StaticShadowSet {
  public:
    struct Caster {
      const void* object = nullptr;
      std::weak_ptr<const void> lifetime; // of the object
      const void* model = nullptr;
      glm::mat4 matrix{1.0f};
      uint32_t triangleCount = 0;
      bool castsShadows = true;
      // Cut out by its texture's alpha, which the merged BLAS's opaque triangles cannot do
      bool alphaCutout = false;
      // False when some light is shadowed by other casters and not by this one, which needs an instance of its own
      bool shadowsEveryLight = true;
      // Never to be merged, however still it holds
      bool staysApart = false;
    };

    // A caster that differs from what the last update was given at its index
    struct ChangedCaster {
      uint32_t index = 0;
      Caster caster;
    };

    // Frames a caster holds still before it can be merged, and the fewest between rebuilds that only add casters
    static constexpr uint64_t s_settleFrames = 60;

    // Frames after a model gained or lost levels of detail in which nothing is merged. While some do, others follow, and
    // each would have the BLAS built again.
    static constexpr uint64_t s_streamedSettleFrames = 600;

    // Merging copies each caster's triangles, which instancing shares, so this bounds the memory and the rebuild time.
    // Casters that don't fit keep their own instances. It also stays under every device's per-BLAS limits.
    static constexpr uint64_t s_maxMergedTriangles = 1u << 21;

    // Call once a frame with every traced object, or updateChanged when the list is the last one's. True when the merged
    // casters changed, so the BLAS must be rebuilt before this frame traces: a merged caster that moved, changed model,
    // stopped casting or went away leaves at once. When that follows the last rebuild closely, every caster leaves with
    // it, so a burst cannot rebuild every frame.
    [[nodiscard]] bool update(const std::span<const Caster> casters)
    {
      ++m_frame;

      const uint64_t listBefore = std::exchange(m_listFrame, m_frame);

      // The last update's casters, which add asks before the map
      std::swap(m_current, m_previous);
      std::swap(m_currentObjects, m_previousObjects);
      m_current.clear();
      m_currentObjects.clear();

      bool removed = false;

      for (const Caster& caster : casters)
      {
        removed |= add(caster, listBefore);
      }

      removed |= forgetUnseen();

      forgetMergedTriangles();

      return decide(removed);
    }

    // The same as update with the last one's objects in the last one's order, of which only these differ
    [[nodiscard]] bool updateChanged(const std::span<const ChangedCaster> changed)
    {
      ++m_frame;

      bool removed = false;

      for (const auto& [index, caster] : changed)
      {
        Entry& entry = *m_current[index];

        removed |= track(entry, caster, false, m_listFrame);
        noteFit(entry);
      }

      return decide(removed);
    }

    // Of the caster at this index in the last update
    [[nodiscard]] bool isMerged(const size_t index) const
    {
      return m_current[index]->merged;
    }

  private:
    struct Entry {
      std::weak_ptr<const void> lifetime;
      const void* model = nullptr;
      glm::mat4 matrix{1.0f};
      uint64_t stillSince = 0;
      uint64_t seenFrame = 0;
      uint32_t triangleCount = 0;
      bool castsShadows = true;
      bool alphaCutout = false;
      bool shadowsEveryLight = true;
      bool staysApart = false;
      bool merged = false;
      // Left the merged set once, so it stays its own instance
      bool restless = false;
    };

    // Takes the caster into the list; true when that took it out of the merged set
    [[nodiscard]] bool add(const Caster& caster,
                           const uint64_t listBefore)
    {
      // A frame's casters mostly come in the last one's order, which saves looking each up. Every entry of the last
      // update was seen in it, so forgetUnseen erased none of them.
      const size_t index = m_current.size();
      const bool sameAsBefore = index < m_previous.size() && m_previousObjects[index] == caster.object;
      Entry* known = sameAsBefore ? m_previous[index] : nullptr;
      bool inserted = false;

      if (!known)
      {
        const auto [found, emplaced] = m_entries.try_emplace(caster.object);
        known = &found->second;
        inserted = emplaced;
      }

      m_current.push_back(known);
      m_currentObjects.push_back(caster.object);

      return track(*known, caster, inserted, listBefore);
    }

    // Brings the caster's entry up to date; true when that took it out of the merged set. listBefore is the frame of
    // the list the caster was last looked for in.
    [[nodiscard]] bool track(Entry& entry,
                             const Caster& caster,
                             bool inserted,
                             const uint64_t listBefore)
    {
      bool removed = false;

      // A new object at a released one's address is not the old one
      if (!inserted && entry.lifetime.expired())
      {
        removed = entry.merged;
        entry = {};
        forgetMergedTriangles();
        inserted = true;
      }
      else if (!inserted && entry.seenFrame != listBefore)
      {
        // Hidden until now, which counts as moving in the frame before this one
        entry.stillSince = m_frame - 1;
      }

      if (!inserted && entry.model == caster.model && entry.triangleCount != caster.triangleCount)
      {
        m_streamedFrame = m_frame;

        if (entry.merged)
        {
          forgetMergedTriangles();
        }
      }

      // Not a move: a caster that turns cut out or to stay apart, or stops shadowing every light, leaves, and may merge
      // again once it is back and has settled
      if (!inserted && mergesOtherwise(entry, caster))
      {
        removed |= entry.merged;
        unmerge(entry);
        entry.stillSince = m_frame;
      }

      entry.alphaCutout = caster.alphaCutout;
      entry.shadowsEveryLight = caster.shadowsEveryLight;
      entry.staysApart = caster.staysApart;
      entry.triangleCount = caster.triangleCount;

      if (inserted || differs(entry, caster))
      {
        removed |= leave(entry);
        entry.lifetime = caster.lifetime;
        entry.model = caster.model;
        entry.matrix = caster.matrix;
        entry.castsShadows = caster.castsShadows;
        entry.stillSince = m_frame;
      }

      entry.seenFrame = m_listFrame;

      return removed;
    }

    // Whether what lets the caster into the merged set, but for its shape and place, is not what it was
    [[nodiscard]] static bool mergesOtherwise(const Entry& entry,
                                              const Caster& caster)
    {
      return entry.alphaCutout != caster.alphaCutout || entry.shadowsEveryLight != caster.shadowsEveryLight ||
             entry.staysApart != caster.staysApart;
    }

    // After the casters are up to date: merges, or takes apart, what this frame calls for
    [[nodiscard]] bool decide(const bool removed)
    {
      if (isStreaming())
      {
        return stopMerging(removed);
      }

      // A burst: none turns restless for this, and they merge again once the usual gap has passed
      if (removed && !gapHasPassed())
      {
        unmergeAll();
      }
      else if (removed || (gapHasPassed() && anyFits()))
      {
        mergeFitting();
      }
      else
      {
        return false;
      }

      m_lastRebuild = m_frame;

      return true;
    }

    [[nodiscard]] static bool differs(const Entry& entry,
                                      const Caster& caster)
    {
      return entry.model != caster.model || entry.matrix != caster.matrix || entry.castsShadows != caster.castsShadows;
    }

    // A hidden object is kept while it lives, so that one that blinks does not rebuild the BLAS again and again
    [[nodiscard]] bool forgetUnseen()
    {
      bool removed = false;

      std::erase_if(m_entries, [this, &removed](auto& item) {
        Entry& entry = item.second;
        if (entry.seenFrame == m_frame)
        {
          return false;
        }

        removed |= leave(entry);

        return entry.lifetime.expired();
      });

      return removed;
    }

    [[nodiscard]] bool gapHasPassed() const
    {
      return m_frame - m_lastRebuild >= s_settleFrames;
    }

    [[nodiscard]] bool isStreaming() const
    {
      return m_streamedFrame > 0 && m_frame - m_streamedFrame < s_streamedSettleFrames;
    }

    // Returns whether any were merged
    [[nodiscard]] bool stopMerging(const bool removed)
    {
      if (!removed && countMergedTriangles() == 0)
      {
        return false;
      }

      unmergeAll();
      m_lastRebuild = m_frame;

      return true;
    }

    [[nodiscard]] uint64_t countMergedTriangles()
    {
      if (!m_mergedTriangles)
      {
        uint64_t triangles = 0;

        for (const Entry* entry : m_current)
        {
          triangles += entry->merged ? entry->triangleCount : 0;
        }

        m_mergedTriangles = triangles;
      }

      return *m_mergedTriangles;
    }

    // What is merged, or how much that is, changed: both are worked out again when next needed
    void forgetMergedTriangles()
    {
      m_mergedTriangles.reset();
      m_fitFrame = s_unknownFrame;
    }

    [[nodiscard]] bool fits(const Entry& entry,
                            const uint64_t mergedTriangles) const
    {
      return isEligible(entry, mergedTriangles) && m_frame >= settledFrame(entry);
    }

    // Walks the casters only from the first frame in which one of them could fit
    [[nodiscard]] bool anyFits()
    {
      if (m_fitFrame != s_unknownFrame && m_frame < m_fitFrame)
      {
        return false;
      }

      const uint64_t triangles = countMergedTriangles();

      m_fitFrame = s_neverFrame;

      for (const Entry* entry : m_current)
      {
        if (isEligible(*entry, triangles))
        {
          m_fitFrame = std::min(m_fitFrame, settledFrame(*entry));
        }
      }

      return m_frame >= m_fitFrame;
    }

    // Keeps the bound below a changed caster's own frame
    void noteFit(const Entry& entry)
    {
      // A known frame goes with a known count
      if (m_fitFrame != s_unknownFrame && isEligible(entry, *m_mergedTriangles))
      {
        m_fitFrame = std::min(m_fitFrame, settledFrame(entry));
      }
    }

    void mergeFitting()
    {
      uint64_t triangles = countMergedTriangles();

      for (Entry* entry : m_current)
      {
        if (fits(*entry, triangles))
        {
          entry->merged = true;
          triangles += entry->triangleCount;
        }
      }

      forgetMergedTriangles();
      m_mergedTriangles = triangles;
    }

    void unmergeAll()
    {
      for (Entry* entry : m_current)
      {
        entry->merged = false;
      }

      forgetMergedTriangles();
      m_mergedTriangles = 0;
    }

    void unmerge(Entry& entry)
    {
      if (entry.merged)
      {
        entry.merged = false;
        forgetMergedTriangles();
      }
    }

    [[nodiscard]] bool leave(Entry& entry)
    {
      if (!entry.merged)
      {
        return false;
      }

      unmerge(entry);
      entry.restless = true;

      return true;
    }

    [[nodiscard]] static uint64_t settledFrame(const Entry& entry)
    {
      return entry.stillSince + s_settleFrames;
    }

    // Everything but having settled
    [[nodiscard]] static bool isEligible(const Entry& entry,
                                         const uint64_t mergedTriangles)
    {
      return !entry.merged && !entry.restless && entry.castsShadows && !entry.alphaCutout && entry.shadowsEveryLight &&
             !entry.staysApart && entry.triangleCount > 0 &&
             mergedTriangles + entry.triangleCount <= s_maxMergedTriangles && canTransform(entry.matrix);
    }

    // A build takes only finite matrices with an invertible upper 3x3; a flattened object stays its own instance
    [[nodiscard]] static bool canTransform(const glm::mat4& matrix)
    {
      for (int column = 0; column < 4; ++column)
      {
        for (int row = 0; row < 4; ++row)
        {
          if (!std::isfinite(matrix[column][row]))
          {
            return false;
          }
        }
      }

      return glm::determinant(glm::mat3(matrix)) != 0.0f;
    }

    // Node based, so the pointers in m_current survive insertions and the erasing of other entries
    std::unordered_map<const void*, Entry> m_entries;
    std::vector<Entry*> m_current;
    // The object of each of m_current, and both lists as the update before left them
    std::vector<const void*> m_currentObjects;
    std::vector<Entry*> m_previous;
    std::vector<const void*> m_previousObjects;

    static constexpr uint64_t s_unknownFrame = 0;
    static constexpr uint64_t s_neverFrame = std::numeric_limits<uint64_t>::max();

    // Of the merged casters, while known
    std::optional<uint64_t> m_mergedTriangles;
    // No caster can fit in a frame before this one
    uint64_t m_fitFrame = s_unknownFrame;

    uint64_t m_frame = 0;
    // The last update that was given the whole list
    uint64_t m_listFrame = 0;
    uint64_t m_lastRebuild = 0;
    // The last in which a model had other levels than before, 0 for none
    uint64_t m_streamedFrame = 0;
  };

} // namespace vke

#endif //VKE_STATICSHADOWSET_H
