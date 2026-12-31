// Headless checks of which traced objects the ray tracer writes again: every copy of a frame's per object data, written
// only where TracedChanges says, must equal one written whole, and one changed object among many must be the only one
// written. No engine, no GPU: ctest runs this.
#include "source/components/renderingManager/renderer3D/TracedChanges.h"
#include "../objectSubmission/Allocations.h"
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <random>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace {

  using vke::TextureSlots;
  using vke::TracedChanges;

  int g_checks = 0;
  int g_failures = 0;

  void check(const bool condition,
             const std::string& name)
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

  // What one frame wrote
  struct Work {
    uint64_t meshWrites = 0;
    uint64_t instanceWrites = 0;
    uint64_t casters = 0;
    // The indices the instance walks went over
    uint64_t walked = 0;

    bool operator==(const Work&) const = default;
  };

  // Where a frame stops with an exception
  enum class Fault {
    none,
    beforeCompare,
    betweenRanges,
    beforeMeshes,
    beforeCasters,
    beforeInstances
  };

  struct Thrown {};

  struct Totals {
    uint64_t thrown = 0;
    uint64_t longBehind = 0;
    uint64_t mismatches = 0;
    uint64_t casterMismatches = 0;
    uint64_t reads = 0;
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
      addObjects(24);
    }

    // Objects to submit, the first listed of them in the list
    void addObjects(const size_t count,
                    const size_t listed = 0)
    {
      m_objects.resize(count);

      for (Object& object : m_objects)
      {
        object.revision = ++m_revision;
        object.texture = static_cast<int>(below(g_textures.size()));
        object.specularMap = static_cast<int>(below(g_textures.size()));
      }

      for (size_t i = 0; i < listed; ++i)
      {
        m_list.push_back(static_cast<int>(i));
      }
    }

    void run(const int frames)
    {
      m_quiet = false;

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

        // Frames that use one copy leave the others behind
        m_stuck = chance(0.02) ? 20 : std::max(m_stuck - 1, 0);
        const Fault fault = chance(0.2) ? static_cast<Fault>(below(6)) : Fault::none;
        static_cast<void>(trace(m_stuck > 0 ? 0 : below(m_copies.size()), fault));
      }

      settle();
    }

    // One frame with no chance in it
    Work step(const size_t copy)
    {
      scroll();
      gate();

      return trace(copy % m_copies.size(), Fault::none);
    }

    [[nodiscard]] size_t getCopyCount() const { return m_copies.size(); }

    void move(const int id) { m_objects[static_cast<size_t>(id)].revision = ++m_revision; }

    void scroll(const int id)
    {
      move(id);
      m_objects[static_cast<size_t>(id)].scrolls = true;
    }

  private:
    std::mt19937 m_random;
    std::vector<Object> m_objects = std::vector<Object>(24);
    std::vector<int> m_list;
    std::vector<Copy> m_copies;
    Totals& m_totals;
    Work m_work;
    Fault m_fault = Fault::none;
    // No buffer is replaced and no shadow set is lost by chance
    bool m_quiet = true;
    int m_stuck = 0;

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

    void failAt(const Fault fault)
    {
      if (m_fault == fault)
      {
        ++m_totals.thrown;
        throw Thrown {};
      }
    }

    // Three at a time, as the pool's threads would take them
    auto parallel(const bool comparing)
    {
      return [this, comparing](const uint32_t count, auto&& body) {
        for (uint32_t begin = 0; begin < count; begin += 3)
        {
          if (comparing && begin > 0)
          {
            failAt(Fault::betweenRanges);
          }

          body(begin, std::min(begin + 3, count));
        }

        m_work.walked += comparing ? 0 : count;
      };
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

      const bool moved = m_traced.hasGeometryMoved(m_geometry);

      m_traced.compare({ .version = m_version, .geometry = m_geometry }, parallel(true), [&](const uint32_t i) {
        ++m_totals.reads;
        const Object& object = objectAt(i);

        return TracedChanges::Input {
          .object = &object,
          .state = { object.revision, object.mask, object.cutoff },
          .texture = &g_textures[static_cast<size_t>(object.texture)],
          .specularMap = &g_textures[static_cast<size_t>(object.specularMap)],
          .scrolls = object.scrolls,
          .always = moved
        };
      });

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
      if (!m_quiet && chance(0.03))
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
        m_work.casters += m_list.size();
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
        ++m_work.casters;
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

    // As updateMeshInfos
    void writeMeshes(Copy& copy)
    {
      const auto count = static_cast<uint32_t>(m_list.size());

      if (std::max(count, 1u) > copy.meshes.size())
      {
        copy.meshes.assign(std::max(count, 1u) + below(4), {});
        copy.meshesWrittenAt = 0;
      }

      if (count == 0)
      {
        copy.meshes[0] = {};
      }

      m_traced.forEachMeshBehind(copy.meshesWrittenAt, [&](const uint32_t i) {
        copy.meshes[i] = meshOf(i, m_traced.getTextureSlots(i));
        ++m_work.meshWrites;
      });

      copy.meshesWrittenAt = m_traced.getFrame();
    }

    // As buildTLAS and populateObjectInstances
    void writeInstances(Copy& copy)
    {
      const auto count = static_cast<uint32_t>(m_list.size());

      if (count > copy.instances.size())
      {
        copy.instances.assign(count + 8, {});
        copy.instancesWrittenAt = 0;
      }

      if (std::exchange(m_tracedMerged, m_merged) != m_merged)
      {
        m_traced.changeInstances();
      }

      m_traced.forEachInstanceBehind(copy.instancesWrittenAt, parallel(false), [&](const uint32_t i) {
        copy.instances[i] = instanceOf(i);
        ++m_work.instanceWrites;
      });

      copy.instancesWrittenAt = m_traced.getFrame();

      // The volume chunks', cloud's and foliage's instances follow the objects'
      std::fill(copy.instances.begin() + count, copy.instances.end(), InstanceData{});
    }

    // As RayTracer::prepare
    void prepare(Copy& copy)
    {
      failAt(Fault::beforeCompare);
      compare();
      failAt(Fault::beforeMeshes);
      writeMeshes(copy);
      failAt(Fault::beforeCasters);
      updateCasters();
      failAt(Fault::beforeInstances);
      writeInstances(copy);

      m_totals.mismatches += isWhole(copy) ? 0 : 1;
    }

    Work trace(const size_t copyIndex,
               const Fault fault)
    {
      m_work = {};
      m_fault = fault;
      Copy& copy = m_copies[copyIndex];

      // A buffer replaced for another reason
      if (!m_quiet && chance(0.02))
      {
        copy = {};
      }

      m_totals.longBehind += copy.instancesWrittenAt != 0 &&
                             m_traced.getFrame() - copy.instancesWrittenAt > TracedChanges::s_listedFrames ? 1 : 0;

      try
      {
        prepare(copy);
      }
      catch (const Thrown&)
      {
      }

      m_fault = Fault::none;

      return m_work;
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

    // Nothing changes any more: once every copy caught up, a frame reads no object and writes nothing
    void settle()
    {
      m_quiet = true;

      for (Object& object : m_objects)
      {
        object.revision = object.scrolls ? ++m_revision : object.revision;
        object.scrolls = false;
      }

      for (size_t i = 0; i < 4 * m_copies.size(); ++i)
      {
        static_cast<void>(step(i));
      }

      for (size_t i = 0; i < 2 * m_copies.size(); ++i)
      {
        const uint64_t reads = m_totals.reads;
        const Work work = step(i);

        m_totals.stillFrames += 1;
        m_totals.stillReads += m_totals.reads - reads + (work == Work {} ? 0 : 1);
      }
    }
  };

  // Another count needs a comparison whatever the caller's version says
  void checkCount()
  {
    TracedChanges traced;

    const auto parallel = [](const uint32_t count, auto&& body) { body(0, count); };
    const auto inputOf = [](uint32_t) { return TracedChanges::Input {}; };

    traced.beginFrame(2);
    traced.compare({ .version = 1 }, parallel, inputOf);
    traced.beginFrame(2);
    check(!traced.needsCompare(1, 0), "the same count and version need no comparison");

    traced.beginFrame(3);
    check(traced.needsCompare(1, 0), "another count needs a comparison");
    check(traced.isListChangedSince(traced.getFrame() - 1), "another count is another list");
  }

  // Some indices change in every frame, their textures too. Once the frame has begun nothing allocates, or an index could
  // have its new state and not be listed.
  void checkListing()
  {
    constexpr uint32_t count = 100;
    TracedChanges traced;
    TextureSlots slots;
    slots.reserve(8);
    std::vector<const void*> textures;
    textures.reserve(8);

    const auto parallel = [](const uint32_t size, auto&& body) { body(0, size); };

    for (uint64_t frame = 1; frame <= 3 * TracedChanges::s_listedFrames; ++frame)
    {
      const auto changed = static_cast<uint32_t>(frame % (count / 4));

      traced.beginFrame(count);
      failAllocation(0);
      traced.compare({ .version = frame }, parallel, [&](const uint32_t i) {
        return TracedChanges::Input { .state = { .revision = i < changed ? frame : 0 },
                                      .texture = &g_textures[i < changed ? 1 + frame % 2 : 0],
                                      .specularMap = &g_textures[0] };
      });
      static_cast<void>(traced.assignTextureSlots(slots, textures));
      failAllocation(-1);

      std::vector<int> writes(count);
      traced.forEachMeshBehind(frame - 1, [&writes](const uint32_t i) { ++writes[i]; });
      check(std::ranges::all_of(writes, [](const int written) { return written <= 1; }), "an index is written once");
      check(std::all_of(writes.begin(), writes.begin() + changed, [](const int written) { return written == 1; }),
            "every changed index is written");
      check(frame == 1 || traced.collectCastersChangedSince(frame - 1).size() ==
              static_cast<size_t>(std::ranges::count(writes, 1)), "and given as a caster once");
    }
  }

  // The work of one frame for each copy
  Work settleAndSum(Scene& scene)
  {
    Work sum;

    for (size_t i = 0; i < scene.getCopyCount(); ++i)
    {
      const Work work = scene.step(i);

      sum.meshWrites += work.meshWrites;
      sum.instanceWrites += work.instanceWrites;
      sum.casters += work.casters;
    }

    return sum;
  }

  // Each copy is behind by as many frames as there are copies, and writes the mover once
  void checkMover(Scene& scene)
  {
    const size_t copies = scene.getCopyCount();

    scene.move(999);
    check(settleAndSum(scene) == Work { .meshWrites = copies, .instanceWrites = copies, .casters = 1 },
          "one moved object is written once per copy");

    for (size_t i = 0; i < 4 * copies; ++i)
    {
      scene.move(999);
      Work work = scene.step(i);
      check(work.walked <= copies, "a mover's frame walks the lists alone");

      work.walked = 0;
      check(work == Work { .meshWrites = 1, .instanceWrites = 1, .casters = 1 }, "a mover is one write of each");
    }

    static_cast<void>(settleAndSum(scene));
  }

  void checkScroller(Scene& scene)
  {
    scene.scroll(998);
    static_cast<void>(settleAndSum(scene));
    static_cast<void>(settleAndSum(scene));

    for (size_t i = 0; i < 4 * scene.getCopyCount(); ++i)
    {
      check(scene.step(i) == Work { .meshWrites = 1 }, "a scroller is one mesh info, no instance and no caster");
    }

    for (size_t i = 0; i < 4 * scene.getCopyCount(); ++i)
    {
      scene.move(999);
      Work work = scene.step(i);
      work.walked = 0;
      check(work == Work { .meshWrites = 2, .instanceWrites = 1, .casters = 1 }, "a scroller beside a mover is no caster");
    }
  }

  // What the frames after changes write among many objects
  void checkCounts()
  {
    constexpr size_t count = 1000;
    Totals totals;
    Scene scene(2, totals);
    scene.addObjects(count, count);

    for (size_t i = 0; i < 2 * scene.getCopyCount(); ++i)
    {
      static_cast<void>(scene.step(i));
    }

    check(scene.step(0) == Work {}, "a still frame writes nothing");
    checkMover(scene);
    checkScroller(scene);

    for (int i = 0; i < 500; ++i)
    {
      scene.move(i);
    }

    check(scene.step(0).walked == count, "many changes are walked whole");
    check(totals.mismatches == 0 && totals.casterMismatches == 0, "every copy equals one written from nothing");
  }

  // A copy written as far back as the lists go, or just past them, gets the change made right after it was written
  void checkBehind()
  {
    for (uint64_t behind = TracedChanges::s_listedFrames - 1; behind <= TracedChanges::s_listedFrames + 2; ++behind)
    {
      Totals totals;
      Scene scene(2, totals);
      scene.addObjects(40, 40);

      for (size_t i = 0; i < 2 * scene.getCopyCount(); ++i)
      {
        static_cast<void>(scene.step(i));
      }

      static_cast<void>(scene.step(1));
      scene.move(7);

      for (uint64_t frame = 1; frame < behind; ++frame)
      {
        static_cast<void>(scene.step(0));
      }

      check(scene.step(1).instanceWrites == 1 && totals.mismatches == 0,
            "a copy " + std::to_string(behind) + " frames behind gets the change");
    }
  }

  void checkRandomScenes()
  {
    Totals totals;

    for (uint32_t seed = 1; seed <= 400; ++seed)
    {
      Scene(seed, totals).run(400);
    }

    std::cout << totals.reads << " reads, " << totals.skipped << " frames skipped, " << totals.thrown << " thrown, "
              << totals.longBehind << " copies past the lists, " << totals.overflows << " overflowing, "
              << totals.mismatches << " mismatches\n";

    check(totals.mismatches == 0, "every copy equals one written whole, texture slots included");
    check(totals.casterMismatches == 0, "the casters given keep the shadow set's side whole");
    check(totals.stillFrames > 0 && totals.stillReads == 0, "a still frame reads no object and writes nothing");
    check(totals.changedCasters > 1000 && totals.skipped > 1000 && totals.thrown > 1000 && totals.longBehind > 100 &&
          totals.overflows > 100, "the scenes change in part, skip frames, throw, fall behind and fill the texture array");
  }

} // namespace

int main()
{
  checkCount();
  checkListing();
  checkCounts();
  checkBehind();
  checkRandomScenes();

  std::cout << g_checks - g_failures << '/' << g_checks << " checks passed\n";

  return g_failures == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
