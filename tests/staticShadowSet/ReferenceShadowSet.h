#ifndef VKE_REFERENCESHADOWSET_H
#define VKE_REFERENCESHADOWSET_H

#include "components/renderingManager/renderer3D/StaticShadowSet.h"
#include <glm/mat3x3.hpp>
#include <glm/matrix.hpp>
#include <algorithm>
#include <cmath>
#include <span>
#include <unordered_map>
#include <utility>
#include <vector>

// The set as it was when every update was given every caster and walked them all, which the set must still decide like

namespace reference {

  class StaticShadowSet {
  public:
    using Caster = vke::StaticShadowSet::Caster;

    static constexpr uint64_t s_settleFrames = vke::StaticShadowSet::s_settleFrames;
    static constexpr uint64_t s_streamedSettleFrames = vke::StaticShadowSet::s_streamedSettleFrames;
    static constexpr uint64_t s_maxMergedTriangles = vke::StaticShadowSet::s_maxMergedTriangles;

    [[nodiscard]] bool update(const std::span<const Caster> casters)
    {
      ++m_frame;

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
      bool restless = false;
    };

    [[nodiscard]] bool track(const Caster& caster)
    {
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

      if (!inserted && (entry.alphaCutout != caster.alphaCutout || entry.shadowsEveryLight != caster.shadowsEveryLight ||
                        entry.staysApart != caster.staysApart))
      {
        removed |= entry.merged;
        entry.merged = false;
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
             !entry.staysApart && entry.triangleCount > 0 && m_frame - entry.stillSince >= s_settleFrames &&
             canTransform(entry.matrix);
    }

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

    std::unordered_map<const void*, Entry> m_entries;
    std::vector<Entry*> m_current;
    std::vector<const void*> m_currentObjects;
    std::vector<Entry*> m_previous;
    std::vector<const void*> m_previousObjects;

    uint64_t m_frame = 0;
    uint64_t m_lastRebuild = 0;
    uint64_t m_streamedFrame = 0;
  };

} // namespace reference

#endif //VKE_REFERENCESHADOWSET_H
