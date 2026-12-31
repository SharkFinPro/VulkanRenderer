#ifndef VKE_STATICSHADOWSET_H
#define VKE_STATICSHADOWSET_H

#include <glm/mat3x3.hpp>
#include <glm/mat4x4.hpp>
#include <glm/matrix.hpp>
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <memory>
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
    };

    // Frames a caster holds still before it can be merged, and the fewest between rebuilds that only add casters
    static constexpr uint64_t s_settleFrames = 60;

    // Frames after a model gained or lost levels of detail in which nothing is merged. While some do, others follow, and
    // each would have the BLAS built again.
    static constexpr uint64_t s_streamedSettleFrames = 600;

    // Merging copies each caster's triangles, which instancing shares, so this bounds the memory and the rebuild time.
    // Casters that don't fit keep their own instances. It also stays under every device's per-BLAS limits.
    static constexpr uint64_t s_maxMergedTriangles = 1u << 21;

    // Call once a frame with every traced object. True when the merged casters changed, so the BLAS must be rebuilt
    // before this frame traces: a merged caster that moved, changed model, stopped casting or went away leaves at once.
    // When that follows the last rebuild closely, every caster leaves with it, so a burst cannot rebuild every frame.
    [[nodiscard]] bool update(const std::span<const Caster> casters)
    {
      ++m_frame;

      // The last update's casters, which track asks before the map
      std::swap(m_current, m_previous);
      std::swap(m_currentObjects, m_previousObjects);
      m_current.clear();
      m_currentObjects.clear();

      bool removed = false;

      for (const Caster& caster : casters)
      {
        removed |= track(caster);
      }

      removed |= forgetUnseen();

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
      bool merged = false;
      // Left the merged set once, so it stays its own instance
      bool restless = false;
    };

    // Brings the caster's entry up to date; true when that took it out of the merged set
    [[nodiscard]] bool track(const Caster& caster)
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

      Entry& entry = *known;
      bool removed = false;

      // A new object at a released one's address is not the old one
      if (!inserted && entry.lifetime.expired())
      {
        removed = entry.merged;
        entry = {};
        inserted = true;
      }

      if (!inserted && entry.model == caster.model && entry.triangleCount != caster.triangleCount)
      {
        m_streamedFrame = m_frame;
      }

      // Not a move: a caster that turns cut out, or stops shadowing every light, leaves, and may merge again once it is
      // back and has settled
      if (!inserted && (entry.alphaCutout != caster.alphaCutout || entry.shadowsEveryLight != caster.shadowsEveryLight))
      {
        removed |= entry.merged;
        entry.merged = false;
        entry.stillSince = m_frame;
      }

      entry.alphaCutout = caster.alphaCutout;
      entry.shadowsEveryLight = caster.shadowsEveryLight;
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

      entry.seenFrame = m_frame;
      m_current.push_back(&entry);
      m_currentObjects.push_back(caster.object);

      return removed;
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
        entry.stillSince = m_frame;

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

    [[nodiscard]] uint64_t countMergedTriangles() const
    {
      uint64_t triangles = 0;

      for (const Entry* entry : m_current)
      {
        triangles += entry->merged ? entry->triangleCount : 0;
      }

      return triangles;
    }

    [[nodiscard]] bool fits(const Entry& entry,
                            const uint64_t mergedTriangles) const
    {
      return isEligible(entry) && mergedTriangles + entry.triangleCount <= s_maxMergedTriangles;
    }

    [[nodiscard]] bool anyFits() const
    {
      const uint64_t triangles = countMergedTriangles();

      return std::ranges::any_of(m_current, [this, triangles](const Entry* entry) { return fits(*entry, triangles); });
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
    }

    void unmergeAll()
    {
      for (Entry* entry : m_current)
      {
        entry->merged = false;
      }
    }

    [[nodiscard]] static bool leave(Entry& entry)
    {
      if (!entry.merged)
      {
        return false;
      }

      entry.merged = false;
      entry.restless = true;

      return true;
    }

    [[nodiscard]] bool isEligible(const Entry& entry) const
    {
      return !entry.merged && !entry.restless && entry.castsShadows && !entry.alphaCutout && entry.shadowsEveryLight &&
             entry.triangleCount > 0 && m_frame - entry.stillSince >= s_settleFrames && canTransform(entry.matrix);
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

    uint64_t m_frame = 0;
    uint64_t m_lastRebuild = 0;
    // The last in which a model had other levels than before, 0 for none
    uint64_t m_streamedFrame = 0;
  };

} // namespace vke

#endif //VKE_STATICSHADOWSET_H
