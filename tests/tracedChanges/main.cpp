// Headless checks of which traced objects the ray tracer writes again: every copy of a frame's per object data, written
// only where TracedChanges says, must equal one written whole. No engine, no GPU: ctest runs this.
#include "source/components/renderingManager/renderer3D/TracedChanges.h"
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <random>
#include <span>
#include <utility>
#include <vector>

namespace {

  using vke::TextureSlots;
  using vke::TracedChanges;

  int g_checks = 0;
  int g_failures = 0;

  void check(const bool condition,
             const char* name)
  {
    ++g_checks;

    if (!condition)
    {
      ++g_failures;
      std::cout << "FAIL: " << name << '\n';
    }
  }

  // Stand-ins for textures: only their addresses are used.
  std::array<int, 12> g_textures {};

  struct Object {
    uint64_t revision = 0;
    uint32_t mask = 1;
    float cutoff = 0.0f;
    int texture = 0;
    int specularMap = 0;
    bool scrolls = false;
    uint32_t scrolled = 0;
  };

  // What the ray tracer writes for an index, in a mesh info and in an instance
  struct MeshData {
    int object = -1;
    uint64_t revision = 0;
    uint64_t geometry = 0;
    float cutoff = 0.0f;
    uint32_t scrolled = 0;
    TracedChanges::Slots slots;

    bool operator==(const MeshData&) const = default;
  };

  struct InstanceData {
    int object = -1;
    uint64_t revision = 0;
    uint64_t geometry = 0;
    uint32_t mask = 0;
    float cutoff = 0.0f;
    uint64_t merged = 0;

    bool operator==(const InstanceData&) const = default;
  };

  struct CasterData {
    int object = -1;
    uint64_t revision = 0;
    uint64_t geometry = 0;
    uint32_t mask = 0;
    float cutoff = 0.0f;
    uint64_t lights = 0;

    bool operator==(const CasterData&) const = default;
  };

  // One frame in flight's buffers
  struct Copy {
    std::vector<MeshData> meshes;
    std::vector<InstanceData> instances;
    uint64_t meshesWrittenAt = 0;
    uint64_t instancesWrittenAt = 0;
  };

  struct Totals {
    uint64_t mismatches = 0;
    uint64_t casterMismatches = 0;
    uint64_t reads = 0;
    uint64_t writes = 0;
    uint64_t stillFrames = 0;
    uint64_t stillReads = 0;
    uint64_t changedCasters = 0;
    uint64_t skipped = 0;
    uint64_t overflows = 0;
  };

  // A renderer and a ray tracer around TracedChanges, with random changes between frames
  class Scene {
  public:
    Scene(const uint32_t seed,
          Totals& totals)
      : m_random(seed),
        m_copies(2 + seed % 2),
        m_totals(totals)
    {
      m_slots.reserve(3 + static_cast<uint32_t>(below(20)));

      for (Object& object : m_objects)
      {
        object.revision = ++m_revision;
        object.texture = static_cast<int>(below(g_textures.size()));
        object.specularMap = static_cast<int>(below(g_textures.size()));
      }
    }

    void run(const int frames)
    {
      for (int frame = 0; frame < frames; ++frame)
      {
        const bool still = chance(0.5);

        if (!still)
        {
          change();
        }

        scroll();
        gate();

        if (chance(0.1))
        {
          ++m_totals.skipped;
          continue;
        }

        trace(below(m_copies.size()));
      }

      settle();
    }

  private:
    std::mt19937 m_random;
    std::vector<Object> m_objects = std::vector<Object>(24);
    std::vector<int> m_list;
    std::vector<Copy> m_copies;
    Totals& m_totals;

    uint64_t m_revision = 0;
    uint64_t m_geometry = 0;
    uint64_t m_merged = 0;
    uint64_t m_lights = 0;

    // Renderer3D's version and what it was made from
    uint64_t m_version = 0;
    std::vector<std::pair<int, Object>> m_seen;

    TracedChanges m_traced;
    TextureSlots m_slots;
    std::vector<const void*> m_textures;
    uint64_t m_tracedMerged = 0;
    uint64_t m_tracedLights = 0;

    // The static shadow set's side
    std::vector<CasterData> m_casters;
    uint64_t m_castersAt = 0;

    bool chance(const double probability)
    {
      return std::uniform_real_distribution<>(0.0, 1.0)(m_random) < probability;
    }

    size_t below(const size_t count)
    {
      return std::uniform_int_distribution<size_t>(0, count - 1)(m_random);
    }

    void change()
    {
      const size_t kind = below(12);

      if (kind <= 1)
      {
        const int id = static_cast<int>(below(m_objects.size()));

        if (std::ranges::find(m_list, id) == m_list.end())
        {
          m_list.insert(m_list.begin() + static_cast<ptrdiff_t>(below(m_list.size() + 1)), id);
        }
      }
      else if (kind == 2)
      {
        ++m_geometry;
      }
      else if (kind == 3)
      {
        ++m_merged;
      }
      else if (kind == 4)
      {
        ++m_lights;
      }
      else if (!m_list.empty())
      {
        changeObject(kind, below(m_list.size()));
      }
    }

    void changeObject(const size_t kind,
                      const size_t index)
    {
      Object& object = m_objects[static_cast<size_t>(m_list[index])];

      switch (kind)
      {
        case 5: m_list.erase(m_list.begin() + static_cast<ptrdiff_t>(index)); break;
        case 6: object.mask ^= 1u << below(4); break;
        case 7: object.cutoff = chance(0.5) ? 0.5f : 0.0f; break;
        case 8:
          object.texture = static_cast<int>(below(g_textures.size()));
          object.revision = ++m_revision;
          break;
        case 9:
          object.specularMap = static_cast<int>(below(g_textures.size()));
          object.revision = ++m_revision;
          break;
        case 10:
          object.scrolls = !object.scrolls;
          object.revision = ++m_revision;
          break;
        default: object.revision = ++m_revision; break;
      }
    }

    void scroll()
    {
      for (const int id : m_list)
      {
        Object& object = m_objects[static_cast<size_t>(id)];
        object.scrolled += object.scrolls ? 1 : 0;
      }
    }

    // As Renderer3D::updateTracedInputs: a new version when the list, an object, a mask or a cutoff differs
    void gate()
    {
      std::vector<std::pair<int, Object>> now;
      bool changed = false;

      for (const int id : m_list)
      {
        const Object& object = m_objects[static_cast<size_t>(id)];
        changed = changed || object.scrolls;
        now.emplace_back(id, object);
      }

      changed = changed || !std::ranges::equal(now, m_seen, [](const auto& a, const auto& b) {
        return a.first == b.first && a.second.revision == b.second.revision && a.second.mask == b.second.mask &&
               a.second.cutoff == b.second.cutoff;
      });

      m_version += changed ? 1 : 0;
      m_seen = std::move(now);
    }

    [[nodiscard]] const Object& objectAt(const uint32_t index) const
    {
      return m_objects[static_cast<size_t>(m_list[index])];
    }

    // As RayTracer::compareTracedObjects
    void compare()
    {
      const auto count = static_cast<uint32_t>(m_list.size());

      m_traced.beginFrame(count);

      if (std::exchange(m_tracedLights, m_lights) != m_lights)
      {
        m_traced.changeCasters();
        m_traced.changeInstances();
      }

      if (m_traced.needsCompare(m_version, m_geometry))
      {
        const bool moved = m_traced.hasGeometryMoved(m_geometry);

        for (uint32_t begin = 0; begin < count; begin += 3)
        {
          m_traced.compare(begin, std::min(begin + 3, count), [&](const uint32_t i) {
            ++m_totals.reads;
            const Object& object = objectAt(i);

            return TracedChanges::Input {
              .object = &object,
              .state = { object.revision, object.mask, object.cutoff },
              .texture = &g_textures[static_cast<size_t>(object.texture)],
              .specularMap = &g_textures[static_cast<size_t>(object.specularMap)],
              .always = moved || object.scrolls
            };
          });
        }

        m_traced.finishCompare(m_version, m_geometry);
      }

      m_totals.overflows += m_traced.assignTextureSlots(m_slots, m_textures) ? 1 : 0;

      // The slots foliage took last frame are given up
      m_totals.mismatches += m_slots.size() == m_textures.size() ? 0 : 1;

      // Foliage takes slots after the objects'
      for (size_t i = below(4); i > 0; --i)
      {
        static_cast<void>(m_slots.assign(&g_textures[below(g_textures.size())]));
      }
    }

    void updateCasters()
    {
      // Merging is off or waits for memory, and the set is a new one after
      if (chance(0.03))
      {
        m_casters.clear();
        m_castersAt = 0;
        return;
      }

      const uint64_t at = std::exchange(m_castersAt, m_traced.getFrame());
      const bool whole = m_traced.isListChangedSince(at);

      if (whole)
      {
        m_casters.assign(m_list.size(), {});
      }

      for (uint32_t i = 0; whole && i < m_casters.size(); ++i)
      {
        m_casters[i] = casterOf(i);
      }

      // The shadow set is given only the changed casters of a list with the same objects
      for (uint32_t i = 0; !whole && i < m_casters.size(); ++i)
      {
        m_totals.casterMismatches += i < m_list.size() && m_casters[i].object == m_list[i] ? 0 : 1;
      }

      for (const uint32_t i : whole ? std::span<const uint32_t>() : m_traced.collectCastersChangedSince(at))
      {
        m_casters[i] = casterOf(i);
        ++m_totals.changedCasters;
      }

      bool matches = m_casters.size() == m_list.size();

      for (uint32_t i = 0; matches && i < m_casters.size(); ++i)
      {
        matches = m_casters[i] == casterOf(i);
      }

      m_totals.casterMismatches += matches ? 0 : 1;
    }

    [[nodiscard]] CasterData casterOf(const uint32_t index) const
    {
      const Object& object = objectAt(index);

      return { m_list[index], object.revision, m_geometry, object.mask, object.cutoff, m_lights };
    }

    [[nodiscard]] MeshData meshOf(const uint32_t index,
                                  const TracedChanges::Slots slots) const
    {
      const Object& object = objectAt(index);

      return { m_list[index], object.revision, m_geometry, object.cutoff, object.scrolled, slots };
    }

    [[nodiscard]] InstanceData instanceOf(const uint32_t index) const
    {
      const Object& object = objectAt(index);

      // A change of the light classes' bits changes every instance's mask
      return { m_list[index], object.revision, m_geometry, object.mask, object.cutoff, m_merged * 1000 + m_lights };
    }

    // As updateMeshInfos and populateObjectInstances
    void write(Copy& copy)
    {
      const auto count = static_cast<uint32_t>(m_list.size());

      if (std::max(count, 1u) > copy.meshes.size() || chance(0.02))
      {
        copy = { std::vector<MeshData>(std::max(count, 1u) + below(4)),
                 std::vector<InstanceData>(std::max(count, 1u) + 8), 0, 0 };
      }

      if (count == 0)
      {
        copy.meshes[0] = {};
      }

      m_traced.forEachBehind(copy.meshesWrittenAt, [&](const uint32_t i) {
        copy.meshes[i] = meshOf(i, m_traced.getTextureSlots(i));
        ++m_totals.writes;
      });

      if (std::exchange(m_tracedMerged, m_merged) != m_merged)
      {
        m_traced.changeInstances();
      }

      for (uint32_t i = 0; m_traced.isAnyInstanceBehind(copy.instancesWrittenAt) && i < count; ++i)
      {
        if (m_traced.isInstanceBehind(i, copy.instancesWrittenAt))
        {
          copy.instances[i] = instanceOf(i);
          ++m_totals.writes;
        }
      }

      copy.meshesWrittenAt = m_traced.getFrame();
      copy.instancesWrittenAt = m_traced.getFrame();

      // The volume chunks', cloud's and foliage's instances follow the objects'
      std::fill(copy.instances.begin() + count, copy.instances.end(), InstanceData{});
    }

    // The copy and the texture array against ones made from nothing
    [[nodiscard]] bool isWhole(const Copy& copy) const
    {
      TextureSlots slots;
      slots.reserve(m_slots.capacity());
      std::vector<const void*> textures;

      const auto take = [&](const int texture) {
        const TextureSlots::Assignment assignment = slots.assign(&g_textures[static_cast<size_t>(texture)]);

        if (assignment.added)
        {
          textures.push_back(&g_textures[static_cast<size_t>(texture)]);
        }

        return assignment.slot;
      };

      bool whole = true;

      for (uint32_t i = 0; i < m_list.size(); ++i)
      {
        const uint32_t texture = take(objectAt(i).texture);
        const uint32_t specularMap = take(objectAt(i).specularMap);

        whole = whole && copy.meshes[i] == meshOf(i, { texture, specularMap }) && copy.instances[i] == instanceOf(i);
      }

      return whole && textures == m_textures;
    }

    void trace(const size_t copyIndex)
    {
      compare();
      updateCasters();
      write(m_copies[copyIndex]);

      m_totals.mismatches += isWhole(m_copies[copyIndex]) ? 0 : 1;
    }

    // Nothing changes any more: once every copy caught up, a frame reads no object and writes nothing
    void settle()
    {
      for (Object& object : m_objects)
      {
        object.revision = object.scrolls ? ++m_revision : object.revision;
        object.scrolls = false;
      }

      gate();

      for (size_t i = 0; i < 4 * m_copies.size(); ++i)
      {
        // A copy replaced at random is written again, which the writes below leave out
        trace(i % m_copies.size());
        gate();
      }

      for (size_t i = 0; i < 2 * m_copies.size(); ++i)
      {
        Copy& copy = m_copies[i % m_copies.size()];
        const uint64_t reads = m_totals.reads;
        const uint64_t writes = m_totals.writes;

        compare();

        const bool caughtUp = !m_traced.isAnyInstanceBehind(copy.instancesWrittenAt);

        m_traced.forEachBehind(copy.meshesWrittenAt, [this](uint32_t) { ++m_totals.writes; });

        m_totals.stillFrames += 1;
        m_totals.stillReads += m_totals.reads - reads + (m_totals.writes - writes) + (caughtUp ? 0 : 1);
        check(m_traced.collectCastersChangedSince(m_traced.getFrame() - 1).empty(), "a still frame changes no caster");
      }
    }
  };

  // Another count needs a comparison whatever the caller's version says
  void checkCount()
  {
    TracedChanges traced;

    traced.beginFrame(2);
    traced.finishCompare(1, 0);
    traced.beginFrame(2);
    check(!traced.needsCompare(1, 0), "the same count and version need no comparison");

    traced.beginFrame(3);
    check(traced.needsCompare(1, 0), "another count needs a comparison");
    check(traced.isListChangedSince(traced.getFrame() - 1), "another count is another list");
  }

  void checkRandomScenes()
  {
    Totals totals;

    for (uint32_t seed = 1; seed <= 400; ++seed)
    {
      Scene(seed, totals).run(400);
    }

    std::cout << totals.reads << " reads, " << totals.writes << " writes, " << totals.skipped << " frames skipped, "
              << totals.overflows << " overflowing, " << totals.mismatches << " mismatches\n";

    check(totals.mismatches == 0, "every copy equals one written whole, texture slots included");
    check(totals.casterMismatches == 0, "the casters given keep the shadow set's side whole");
    check(totals.stillFrames > 0 && totals.stillReads == 0, "a still frame reads no object and writes nothing");
    check(totals.changedCasters > 1000 && totals.skipped > 1000 && totals.overflows > 100,
          "the scenes change in part, skip frames and fill the texture array");
  }

} // namespace

int main()
{
  checkCount();
  checkRandomScenes();

  std::cout << g_checks - g_failures << '/' << g_checks << " checks passed\n";

  return g_failures == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
