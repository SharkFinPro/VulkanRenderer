#ifndef VKE_KEPTSHADOWLISTS_H
#define VKE_KEPTSHADOWLISTS_H

#include "DrawOrder.h"
#include "DrawRun.h"
#include "SlotChanges.h"
#include "components/lighting/lights/ShadowBias.h"
#include "components/lighting/lights/ShadowQuality.h"
#include "components/renderingManager/ViewMask.h"
#include "utilities/Bounds.h"
#include "utilities/ChangeMarks.h"
#include "utilities/Frustum.h"
#include <glm/mat4x4.hpp>
#include <glm/vec3.hpp>
#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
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
    // entryMasks holds those of the slots that are in the scene, in slot order. A slot with another mask is marked.
    void gather(const std::span<const uint32_t> inScene,
                const std::span<const ViewMask> entryMasks,
                ChangeMarks& marks)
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
          marks.mark(slot);
        }
      }
    }

    [[nodiscard]] std::span<const ViewMask> get() const { return m_masks; }

  private:
    std::vector<ViewMask> m_masks;
  };

  // What the lists are cut from
  struct ShadowCasters {
    // The scene slots, in the order the lists draw them (drawsBefore)
    std::span<const uint32_t> order;
    const RunGroups& groups;
    std::span<const AABB> bounds;
    const CasterViewMasks& viewMasks;
    const SlotChanges& changes; // After the frame's take
  };

  // A frame's write is begin, one add per shadow map and finish. The maps' slots go one after the other from the start of
  // the draw slots, where nothing else may write, so a copy of the buffer keeps what it holds of a list that is neither
  // built again nor moved.
  //
  // A map holds, per slot, the faces whose list would have it. That is computed again only for the slots marked since the
  // last finished write, and the lists are put together again only when a slot joined or left a face, or what the runs
  // hold changed, so a caster that stays in its faces costs one test per map.
  class KeptShadowLists {
  public:
    // The number of scene slots, before they are written: a slot past the last number is marked
    void resizeSlots(const size_t count)
    {
      const size_t before = m_marks.size();
      m_marks.resize(count);

      for (size_t slot = before; slot < count; ++slot)
      {
        m_marks.mark(slot);
      }
    }

    // A slot is marked when its box is another, or its view mask (CasterViewMasks); from any thread
    [[nodiscard]] ChangeMarks& getSlotMarks() { return m_marks; }

    // Boxes may have changed unmarked: every map looks at every slot again
    void invalidate() { m_finished = false; }

    // copy is the frame in flight whose draw slots are written; generation is another whenever their buffer is. The maps
    // of a light type are added in LightingManager's order.
    void begin(const uint32_t copy,
               const uint64_t generation,
               const std::span<uint32_t> drawSlots,
               const size_t pointMaps,
               const size_t spotMaps)
    {
      clear();

      // A write that did not finish has taken marks that some maps never saw, so that no map is current
      m_write += m_finished ? 1 : 2;
      m_finished = false;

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

      takeMarks();
    }

    // The next map of the key's light type. parallel(count, body) calls body(begin, end) for ranges that together are
    // [0, count), from any threads.
    template <typename Parallel>
    void add(const ShadowListKey& key,
             const ShadowCasters& casters,
             Parallel&& parallel)
    {
      const bool point = key.faces == 6;
      Group& group = point ? m_point : m_spot;
      Written& written = (point ? m_copies[m_copy].point : m_copies[m_copy].spot)[group.count];
      Map& map = group.maps[group.count];
      const auto runs = std::span(group.runs).subspan(group.count * key.faces, key.faces);

      update(map, key, casters, parallel, runs);

      place(map, written, runs);

      ++group.count;
    }

    // Returns the offset after the last map's slots
    [[nodiscard]] uint32_t finish()
    {
      m_copies[m_copy].whole = true;
      m_finished = true;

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

    // Slots tested against a map, maps put together and draw slots written since the start
    [[nodiscard]] uint64_t getClassifiedCount() const { return m_classified; }
    [[nodiscard]] uint64_t getBuildCount() const { return m_builds; }
    [[nodiscard]] uint64_t getWrittenSlotCount() const { return m_writtenSlots; }

  private:
    struct Map {
      ShadowListKey key;
      // Per slot, the bits of the faces whose list has it while it is in the scene
      std::vector<uint8_t> memberships;
      // The slots of its lists, one after the other
      std::vector<uint32_t> slots;
      uint64_t classifiedIn = 0; // The write memberships is of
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

    void takeMarks()
    {
      m_marked.clear();
      m_marked.reserve(m_marks.size());

      for (size_t word = 0; word < ChangeMarks::wordsFor(m_marks.size()); ++word)
      {
        for (uint64_t bits = m_marks.takeWord(word); bits != 0; bits &= bits - 1)
        {
          m_marked.push_back(static_cast<uint32_t>(word * ChangeMarks::s_wordBits + std::countr_zero(bits)));
        }
      }
    }

    template <typename Parallel>
    void update(Map& map,
                const ShadowListKey& key,
                const ShadowCasters& casters,
                Parallel& parallel,
                const std::span<std::vector<DrawRun>> runs)
    {
      // One that missed a write has seen neither its marks nor, perhaps, all of its own last test
      const bool missed = map.classifiedIn + 1 != m_write;

      if (missed)
      {
        map.builtAt = 0;
      }

      const bool whole = missed || map.key != key;
      map.key = key;

      if (classify(map, whole, casters, parallel))
      {
        map.builtAt = 0;
      }

      map.classifiedIn = m_write;

      if (isCurrent(map, casters.changes))
      {
        map.builtAt = casters.changes.getFrame();
      }
      else
      {
        build(map, casters, runs);
      }
    }

    // Whether the lists hold nothing of a slot that changed since they were put together, or last found current. The
    // others keep their order among themselves, and every slot that left a face was told of by classify.
    [[nodiscard]] static bool isCurrent(const Map& map,
                                        const SlotChanges& changes)
    {
      if (map.builtAt == 0)
      {
        return false;
      }

      if (!changes.changedSince(map.builtAt))
      {
        return true;
      }

      return map.builtAt == changes.getTakenSince() && !changes.isAllTaken() &&
             std::ranges::none_of(changes.getTaken(), [&map](const uint32_t slot) { return map.memberships[slot] != 0; });
    }

    // Whether a slot past the count is in a face
    [[nodiscard]] static bool dropsSlots(const Map& map,
                                         const size_t count)
    {
      const auto dropped = std::span(map.memberships).subspan(std::min(count, map.memberships.size()));

      return std::ranges::any_of(dropped, [](const uint8_t faces) { return faces != 0; });
    }

    [[nodiscard]] static uint8_t facesOf(const ShadowListKey& key,
                                         const std::array<Frustum, 6>& frusta,
                                         const ShadowCasters& casters,
                                         const uint32_t slot)
    {
      const AABB& bounds = casters.bounds[slot];

      // A point light's faces take what is within its shadow range
      if (!slotShadowsLight(casters.viewMasks.get(), slot, key.lightMask) ||
          (key.faces == 6 && !intersectsSphere(bounds, key.position, key.range)) ||
          isSmallShadowCaster(bounds, key.position, key.texelPerDepth, key.minCasterTexels))
      {
        return 0;
      }

      uint32_t faces = 0;

      for (uint32_t face = 0; face < key.faces; ++face)
      {
        faces |= frusta[face].intersects(bounds) ? 1u << face : 0u;
      }

      return static_cast<uint8_t>(faces);
    }

    // Tests all slots, or the marked ones, against the map. Returns whether one joined or left a face, or is gone from
    // one.
    template <typename Parallel>
    [[nodiscard]] bool classify(Map& map,
                                const bool whole,
                                const ShadowCasters& casters,
                                Parallel& parallel)
    {
      std::atomic<bool> changed { dropsSlots(map, m_marks.size()) };
      map.memberships.resize(m_marks.size());

      const auto count = static_cast<uint32_t>(whole ? m_marks.size() : m_marked.size());
      std::array<Frustum, 6> frusta {};

      for (uint32_t face = 0; face < map.key.faces; ++face)
      {
        frusta[face] = Frustum::fromViewProjection(map.key.viewProjections[face]);
      }

      parallel(count, [&](const uint32_t begin, const uint32_t end) {
        bool differs = false;

        for (uint32_t i = begin; i < end; ++i)
        {
          const uint32_t slot = whole ? i : m_marked[i];
          const uint8_t faces = facesOf(map.key, frusta, casters, slot);

          differs = differs || faces != map.memberships[slot];
          map.memberships[slot] = faces;
        }

        if (differs)
        {
          changed.store(true, std::memory_order_relaxed);
        }
      });

      m_classified += count;

      return changed.load(std::memory_order_relaxed);
    }

    // With room to grow into, so that counts that go up and down in a moving scene do not allocate
    template <typename T>
    static void reserveRoom(std::vector<T>& vector,
                            const size_t size,
                            const size_t most)
    {
      if (size > vector.capacity())
      {
        vector.reserve(std::min(size * 2, most));
      }
    }

    // Calls visit(face) for the faces of the slot
    template <typename Visit>
    static void forEachFace(const uint8_t faces,
                            const Visit& visit)
    {
      for (uint32_t bits = faces; bits != 0; bits &= bits - 1)
      {
        visit(static_cast<uint32_t>(std::countr_zero(bits)));
      }
    }

    // Empties the runs and sizes the map's slots. Returns where each face's slots start.
    [[nodiscard]] static std::array<uint32_t, 6> layOut(Map& map,
                                                        const ShadowCasters& casters,
                                                        const std::span<std::vector<DrawRun>> runs)
    {
      std::array<uint32_t, 6> next {};

      for (const uint32_t slot : casters.order)
      {
        forEachFace(map.memberships[slot], [&next](const uint32_t face) { ++next[face]; });
      }

      const std::span<const DrawRun> groups = casters.groups.getRuns();
      uint32_t total = 0;

      for (uint32_t face = 0; face < map.key.faces; ++face)
      {
        const uint32_t size = next[face];
        next[face] = total;
        total += size;

        runs[face].clear();
        reserveRoom(runs[face], std::min<size_t>(size, groups.size()), groups.size());
      }

      reserveRoom(map.slots, total, casters.order.size() * map.key.faces);
      map.slots.resize(total);

      return next;
    }

    // Each list is a subsequence of the order, so one walk over it fills them all, sorted and grouped
    void build(Map& map,
               const ShadowCasters& casters,
               const std::span<std::vector<DrawRun>> runs)
    {
      map.builtAt = 0;
      map.offset = 0;

      // Where each face's next slot goes
      std::array<uint32_t, 6> next = layOut(map, casters, runs);
      std::array<uint32_t, 6> last {};
      const std::span<const DrawRun> groups = casters.groups.getRuns();
      const std::span<const uint32_t> groupOf = casters.groups.getGroupOf();

      for (size_t i = 0; i < casters.order.size(); ++i)
      {
        const uint32_t slot = casters.order[i];
        const uint32_t group = groupOf[i];

        forEachFace(map.memberships[slot], [&](const uint32_t face) {
          std::vector<DrawRun>& list = runs[face];

          if (list.empty() || last[face] != group)
          {
            last[face] = group;
            list.push_back(groups[group]);
            list.back().firstInstance = next[face];
          }

          ++list.back().instanceCount;
          map.slots[next[face]++] = slot;
        });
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

    // The slots to test again, set until a write takes them
    ChangeMarks m_marks;
    // Counts the writes, and skips one after a write that did not finish
    uint64_t m_write = 0;
    bool m_finished = false;

    // The write in progress
    uint32_t m_copy = 0;
    std::span<uint32_t> m_drawSlots;
    uint32_t m_offset = 0;

    // The marks the write took
    std::vector<uint32_t> m_marked;

    uint64_t m_classified = 0;
    uint64_t m_builds = 0;
    uint64_t m_writtenSlots = 0;
  };

} // namespace vke

#endif //VKE_KEPTSHADOWLISTS_H
