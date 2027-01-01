#ifndef VKE_KEPTSHADOWLISTS_H
#define VKE_KEPTSHADOWLISTS_H

#include "DrawRun.h"
#include "SlotChanges.h"
#include "components/lighting/lights/ShadowBias.h"
#include "components/lighting/lights/ShadowQuality.h"
#include "components/renderingManager/ViewMask.h"
#include "utilities/Bounds.h"
#include "utilities/Frustum.h"
#include <glm/mat4x4.hpp>
#include <glm/vec3.hpp>
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

// The object lists of the point and spot light shadow maps, kept between frames while what decides them stays as it was.
// No Vulkan, and no object is read through, so it can be checked headless.

namespace vke {

  // All that decides a light's lists apart from the casters. Compared exactly, so a NaN is never equal.
  struct ShadowListKey {
    glm::vec3 position {};
    float range = 0.0f;
    // The six faces of a point light, or the one of a spot light
    std::array<glm::mat4, 6> viewProjections {};
    uint32_t faces = 0;
    ViewMask lightMask;
    float texelPerDepth = 0.0f;
    float minCasterTexels = 0.0f;

    bool operator==(const ShadowListKey&) const = default;
  };

  [[nodiscard]] inline ShadowListKey pointShadowKey(const glm::vec3& position,
                                                    const float range,
                                                    const std::array<glm::mat4, 6>& viewProjections,
                                                    const ViewMask lightMask,
                                                    const ShadowQuality& quality)
  {
    return { .position = position, .range = range, .viewProjections = viewProjections, .faces = 6,
             .lightMask = lightMask,
             .texelPerDepth = pointShadowTexelPerDepth(static_cast<float>(quality.pointMapSize)),
             .minCasterTexels = quality.minCasterTexels };
  }

  // coneAngle in degrees, from the axis to the edge
  [[nodiscard]] inline ShadowListKey spotShadowKey(const glm::vec3& position,
                                                   const float range,
                                                   const glm::mat4& viewProjection,
                                                   const float coneAngle,
                                                   const ViewMask lightMask,
                                                   const ShadowQuality& quality)
  {
    ShadowListKey key { .position = position, .range = range, .faces = 1, .lightMask = lightMask,
                        .texelPerDepth = spotShadowTexelPerDepth(coneAngle * 2.0f,
                                                                 static_cast<float>(quality.spotMapSize)),
                        .minCasterTexels = quality.minCasterTexels };
    key.viewProjections[0] = viewProjection;

    return key;
  }

  // Per scene entry slot, the views its object is drawn in; gathered only while a light leaves a view out
  class CasterViewMasks {
  public:
    // entryMasks holds those of the slots that are in the scene, in slot order. frame is SlotChanges'.
    void gather(const std::span<const uint32_t> inScene,
                const std::span<const ViewMask> entryMasks,
                const uint64_t frame)
    {
      m_masks.resize(inScene.size());

      for (size_t slot = 0, entry = 0; slot < inScene.size(); ++slot)
      {
        if (!inScene[slot])
        {
          continue;
        }

        if (const ViewMask mask = entryMasks[entry++]; m_masks[slot] != mask)
        {
          m_masks[slot] = mask;
          m_changedAt = frame;
        }
      }
    }

    [[nodiscard]] std::span<const ViewMask> get() const { return m_masks; }

    // The last frame whose gather found another mask
    [[nodiscard]] uint64_t getChangedAt() const { return m_changedAt; }

  private:
    std::vector<ViewMask> m_masks;
    uint64_t m_changedAt = 0;
  };

  // What the lists are cut from
  struct ShadowCasters {
    // The scene slots, in the order the lists draw them (drawsBefore)
    std::span<const uint32_t> order;
    std::span<const AABB> bounds;
    const CasterViewMasks& viewMasks;
    const SlotChanges& changes;
  };

  // A frame's write is begin, one add per shadow map and finish. The maps' slots go one after the other from the start of
  // the draw slots, where nothing else may write, so a copy of the buffer keeps what it holds of a list that is neither
  // built again nor moved.
  class KeptShadowLists {
  public:
    // copy is the frame in flight whose draw slots are written; generation is another whenever their buffer is. The maps
    // of a light type are added in LightingManager's order.
    void begin(const uint32_t copy,
               const uint64_t generation,
               const std::span<uint32_t> drawSlots,
               const size_t pointMaps,
               const size_t spotMaps)
    {
      clear();

      if (copy >= m_copies.size())
      {
        m_copies.resize(copy + 1);
      }

      Copy& written = m_copies[copy];

      // A write that did not finish may have written over what the records name
      if (!written.whole || written.generation != generation)
      {
        written.point.clear();
        written.spot.clear();
      }

      written.whole = false;
      written.generation = generation;
      // Shrinking forgets the maps past the count, whose slots other lists are about to take
      written.point.resize(pointMaps);
      written.spot.resize(spotMaps);

      m_point.grow(pointMaps, 6);
      m_spot.grow(spotMaps, 1);

      m_copy = copy;
      m_drawSlots = drawSlots;
      m_offset = 0;
    }

    // The next map of the key's light type. makeItem gives the DrawItem of a slot.
    template <typename MakeItem>
    void add(const ShadowListKey& key,
             const ShadowCasters& casters,
             const MakeItem& makeItem)
    {
      const bool point = key.faces == 6;
      Group& group = point ? m_point : m_spot;
      Written& written = (point ? m_copies[m_copy].point : m_copies[m_copy].spot)[group.count];
      Map& map = group.maps[group.count];
      const auto runs = std::span(group.runs).subspan(group.count * key.faces, key.faces);

      if (!isCurrent(map, key, casters))
      {
        build(map, key, casters, makeItem, runs);
      }

      place(map, written, runs);

      ++group.count;
    }

    // Returns the offset after the last map's slots
    [[nodiscard]] uint32_t finish()
    {
      m_copies[m_copy].whole = true;

      return m_offset;
    }

    // No list is current until the next write
    void clear()
    {
      m_point.count = 0;
      m_spot.count = 0;
    }

    // Six lists per point light map, in face order
    [[nodiscard]] std::span<const std::vector<DrawRun>> getPointLists() const
    {
      return std::span(m_point.runs).first(m_point.count * 6);
    }

    [[nodiscard]] std::span<const std::vector<DrawRun>> getSpotLists() const
    {
      return std::span(m_spot.runs).first(m_spot.count);
    }

    [[nodiscard]] const ShadowListKey& getPointKey(const size_t map) const { return m_point.maps[map].key; }
    [[nodiscard]] const ShadowListKey& getSpotKey(const size_t map) const { return m_spot.maps[map].key; }

    // Maps built and draw slots written since the start
    [[nodiscard]] uint64_t getBuildCount() const { return m_builds; }
    [[nodiscard]] uint64_t getWrittenSlotCount() const { return m_writtenSlots; }

  private:
    struct Map {
      ShadowListKey key;
      // The slots of its lists, one after the other
      std::vector<uint32_t> slots;
      uint64_t builtAt = 0; // The SlotChanges frame, or 0 while there is no whole list
      uint64_t version = 0;
      uint32_t offset = 0; // What the runs' firstInstance count from
    };

    // Which list a copy of the draw slots holds for a map, and where
    struct Written {
      uint64_t version = 0;
      uint32_t offset = 0;

      bool operator==(const Written&) const = default;
    };

    // The maps of one light type. Those past the count keep their storage.
    struct Group {
      std::vector<Map> maps;
      std::vector<std::vector<DrawRun>> runs;
      size_t count = 0;

      void grow(const size_t size,
                const size_t faces)
      {
        if (maps.size() < size)
        {
          maps.resize(size);
        }

        if (runs.size() < size * faces)
        {
          runs.resize(size * faces);
        }
      }
    };

    struct Copy {
      uint64_t generation = 0;
      bool whole = false; // Whether its last write finished
      std::vector<Written> point;
      std::vector<Written> spot;
    };

    [[nodiscard]] static bool isCurrent(const Map& map,
                                        const ShadowListKey& key,
                                        const ShadowCasters& casters)
    {
      return map.builtAt != 0 && map.key == key && !casters.changes.changedSince(map.builtAt) &&
             !casters.changes.boundsChangedSince(map.builtAt) &&
             (key.lightMask == ViewMask::all() || casters.viewMasks.getChangedAt() <= map.builtAt);
    }

    void selectCandidates(const ShadowListKey& key,
                          const ShadowCasters& casters)
    {
      m_candidates.clear();

      for (const uint32_t slot : casters.order)
      {
        const AABB& bounds = casters.bounds[slot];

        // A point light's faces take what is within its shadow range
        if (slotShadowsLight(casters.viewMasks.get(), slot, key.lightMask) &&
            (key.faces != 6 || intersectsSphere(bounds, key.position, key.range)) &&
            !isSmallShadowCaster(bounds, key.position, key.texelPerDepth, key.minCasterTexels))
        {
          m_candidates.push_back(slot);
        }
      }
    }

    template <typename MakeItem>
    void build(Map& map,
               const ShadowListKey& key,
               const ShadowCasters& casters,
               const MakeItem& makeItem,
               const std::span<std::vector<DrawRun>> runs)
    {
      map.builtAt = 0;
      map.key = key;
      map.slots.clear();
      map.offset = 0;

      selectCandidates(key, casters);

      for (uint32_t face = 0; face < key.faces; ++face)
      {
        runs[face].clear();
        m_items.clear();

        const Frustum frustum = Frustum::fromViewProjection(key.viewProjections[face]);

        for (const uint32_t slot : m_candidates)
        {
          if (frustum.intersects(casters.bounds[slot]))
          {
            m_items.push_back(makeItem(slot));
          }
        }

        const auto first = static_cast<uint32_t>(map.slots.size());
        map.slots.resize(first + m_items.size());

        [[maybe_unused]] const uint32_t end = buildDrawRuns(m_items, map.slots, first, runs[face]);
      }

      map.version = ++m_builds;
      map.builtAt = casters.changes.getFrame();
    }

    void place(Map& map,
               Written& written,
               const std::span<std::vector<DrawRun>> runs)
    {
      const auto capacity = static_cast<uint32_t>(m_drawSlots.size());
      const auto size = static_cast<uint32_t>(map.slots.size());
      const uint32_t fits = std::min(size, capacity - m_offset);

      for (std::vector<DrawRun>& list : runs)
      {
        for (DrawRun& run : list)
        {
          run.firstInstance += m_offset - map.offset;
        }
      }

      map.offset = m_offset;

      // A list that outgrows the buffer is cut short, as buildDrawRuns does, and built again by the next write
      if (fits < size)
      {
        cut(runs, capacity);
        map.builtAt = 0;
      }

      if (const Written now { map.version, m_offset }; written != now)
      {
        std::ranges::copy(std::span(map.slots).first(fits), m_drawSlots.begin() + m_offset);
        written = now;
        m_writtenSlots += fits;
      }

      m_offset += fits;
    }

    static void cut(const std::span<std::vector<DrawRun>> runs,
                    const uint32_t capacity)
    {
      for (std::vector<DrawRun>& list : runs)
      {
        std::erase_if(list, [capacity](const DrawRun& run) { return run.firstInstance >= capacity; });

        for (DrawRun& run : list)
        {
          run.instanceCount = std::min(run.instanceCount, capacity - run.firstInstance);
        }
      }
    }

    Group m_point;
    Group m_spot;
    std::vector<Copy> m_copies;

    // The write in progress
    uint32_t m_copy = 0;
    std::span<uint32_t> m_drawSlots;
    uint32_t m_offset = 0;

    // Scratch of a build
    std::vector<uint32_t> m_candidates;
    std::vector<DrawItem> m_items;

    uint64_t m_builds = 0;
    uint64_t m_writtenSlots = 0;
  };

} // namespace vke

#endif //VKE_KEPTSHADOWLISTS_H
