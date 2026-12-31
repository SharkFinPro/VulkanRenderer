// Headless checks of which traced objects the ray tracer is told of and writes again (TracedInputs, TracedChanges):
// every copy of a frame's per object data, written only where TracedChanges says, must equal one written from nothing,
// and one changed object among many must be the only one read and written. No engine, no GPU: ctest runs this.
#include "components/renderingManager/renderer3D/RayViewClasses.h"
#include "components/renderingManager/renderer3D/SlotChanges.h"
#include "components/renderingManager/renderer3D/TracedChanges.h"
#include "components/renderingManager/renderer3D/TracedInputs.h"
#include "../objectSubmission/Allocations.h"
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <new>
#include <random>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace {

  using vke::TextureSlots;
  using vke::TracedChanges;
  using vke::ViewMask;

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
    ViewMask views {};
    float cutoff = 0.0f;
    int texture = 0;
    int specularMap = 0;
    bool scrolls = false;
    uint32_t scrolled = 0;
  };

  struct Submission {
    int id = 0;
    bool inScene = true;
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
    uint32_t lights = 0;

    bool operator==(const InstanceData&) const = default;
  };

  struct CasterData {
    int object = -1;
    uint64_t revision = 0;
    uint64_t geometry = 0;
    uint32_t mask = 0;
    float cutoff = 0.0f;
    uint32_t lights = 0;

    bool operator==(const CasterData&) const = default;
  };

  // One frame in flight's buffers
  struct Copy {
    std::vector<MeshData> meshes;
    std::vector<InstanceData> instances;
    uint64_t meshesWrittenAt = 0;
    uint64_t instancesWrittenAt = 0;
  };

  // What one frame did
  struct Work {
    uint64_t reads = 0;
    uint64_t maskCalls = 0;
    uint64_t cutoffCalls = 0;
    uint64_t meshWrites = 0;
    uint64_t instanceWrites = 0;
    uint64_t casters = 0;
    // The indices the instance walks went over
    uint64_t walked = 0;

    bool operator==(const Work&) const = default;
  };

  Work operator+(const Work& a,
                 const Work& b)
  {
    return { a.reads + b.reads, a.maskCalls + b.maskCalls, a.cutoffCalls + b.cutoffCalls,
             a.meshWrites + b.meshWrites, a.instanceWrites + b.instanceWrites, a.casters + b.casters,
             a.walked + b.walked };
  }

  struct Totals {
    uint64_t mismatches = 0;
    uint64_t inputMismatches = 0;
    uint64_t casterMismatches = 0;
    uint64_t busyStillFrames = 0;
    uint64_t changedCasters = 0;
    uint64_t skipped = 0;
    uint64_t thrown = 0;
    uint64_t longBehind = 0;
    uint64_t listed = 0;
    uint64_t overflows = 0;
  };

  // Where a frame stops with an exception
  enum class Fault {
    none,
    inputsCutoff,
    inputsMask,
    beforeCompare,
    wholeCompare,
    listedCompare,
    beforeMeshes,
    beforeCasters,
    beforeInstances
  };

  struct Thrown {};

  // Renderer3D and RayTracer around TracedInputs and TracedChanges
  class Scene {
  public:
    Scene(const uint32_t seed,
          Totals& totals)
      : m_random(seed),
        m_copies(2 + seed % 2),
        m_totals(totals)
    {
      m_slots.reserve(3 + static_cast<uint32_t>(below(20)));
    }

    void addObjects(const size_t count,
                    const size_t submitted,
                    const size_t kept)
    {
      for (size_t i = 0; i < count; ++i)
      {
        Object object;
        object.revision = ++m_revision;
        object.texture = static_cast<int>(below(g_textures.size()));
        object.specularMap = static_cast<int>(below(g_textures.size()));
        object.views = randomViews();
        m_objects.push_back(object);
      }

      for (size_t i = 0; i < submitted; ++i)
      {
        m_submissions.push_back({ static_cast<int>(i) });
      }

      m_kept = kept;
    }

    void run(const int frames)
    {
      m_quiet = false;

      for (int frame = 0; frame < frames; ++frame)
      {
        m_widens = chance(0.05);

        if (chance(0.5))
        {
          change();
        }

        submit();

        // A frame that traces nothing still writes the table
        if (chance(0.1))
        {
          ++m_totals.skipped;
          continue;
        }

        m_stuck = chance(0.02) ? 20 : std::max(m_stuck - 1, 0);
        trace(m_stuck > 0 ? 0 : below(m_copies.size()), chance(0.2) ? static_cast<Fault>(below(9)) : Fault::none,
              chance(0.05));
      }

      settle();
    }

    // One frame with no chance in it
    Work step(const size_t copy)
    {
      submit();

      return trace(copy % m_copies.size(), Fault::none, false);
    }

    [[nodiscard]] size_t getCopyCount() const { return m_copies.size(); }

    void setSteady(const bool steady) { m_steady = steady; }

    void move(const int id) { m_objects[static_cast<size_t>(id)].revision = ++m_revision; }

    void scroll(const int id)
    {
      move(id);
      m_objects[static_cast<size_t>(id)].scrolls = true;
    }

  private:
    std::mt19937 m_random;
    std::vector<Object> m_objects;
    std::vector<Submission> m_submissions;
    std::vector<Copy> m_copies;
    Totals& m_totals;
    Work m_work;
    Fault m_fault = Fault::none;
    bool m_comparesAll = false;
    // Set for frames like the ones before, in which neither TracedInputs nor TracedChanges may allocate
    bool m_steady = false;
    // No buffer is replaced and no shadow set is lost by chance
    bool m_quiet = true;

    uint64_t m_revision = 0;
    uint64_t m_geometry = 0;
    uint64_t m_merged = 0;
    uint64_t m_rebuilds = 0;
    size_t m_kept = 0;
    bool m_widens = false;
    int m_stuck = 0;
    std::vector<ViewMask> m_views { ViewMask::fromBits(1) };
    std::vector<ViewMask> m_lights { ViewMask::all() };

    // The frame's traced list, as SubmittedObjects makes it
    std::vector<uint32_t> m_tracedIndices;
    std::vector<int> m_list;
    std::vector<ViewMask> m_viewMasks;
    uint32_t m_keptTraced = 0;

    vke::SlotChanges m_slotChanges;
    vke::TracedInputs m_inputs;
    vke::RayViewClasses m_classes;
    vke::RayInstanceBits m_bits;
    bool m_bitsMoved = false;

    TracedChanges m_traced;
    TextureSlots m_slots;
    std::vector<const void*> m_textures;
    uint64_t m_tracedMerged = 0;
    uint64_t m_comparedVersion = 0;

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

    ViewMask randomViews()
    {
      return chance(0.6) ? ViewMask::all() : ViewMask::fromBits(1u + static_cast<uint32_t>(below(7)));
    }

    void change()
    {
      const size_t kind = below(15);

      if (kind <= 1)
      {
        insert();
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
        m_views = { randomViews(), randomViews() };
        m_lights = { chance(0.5) ? ViewMask::all() : randomViews(), randomViews() };
      }
      else if (kind == 5)
      {
        m_kept = below(m_submissions.size() + 1);
        ++m_rebuilds;
      }
      else if (kind == 14)
      {
        exchangeInScene();
      }
      else if (!m_submissions.empty())
      {
        changeObject(kind, below(m_submissions.size()));
      }
    }

    // One leaves the traced list as another joins it, which leaves its length
    void exchangeInScene()
    {
      const auto joins = std::ranges::find(m_submissions, false, &Submission::inScene);
      const auto leaves = std::ranges::find(m_submissions, true, &Submission::inScene);

      if (joins != m_submissions.end() && leaves != m_submissions.end())
      {
        joins->inScene = true;
        leaves->inScene = false;
        noteEdit(static_cast<size_t>(joins - m_submissions.begin()), 0);
        noteEdit(static_cast<size_t>(leaves - m_submissions.begin()), 0);
      }
    }

    void insert()
    {
      const int id = static_cast<int>(below(m_objects.size()));

      if (std::ranges::find(m_submissions, id, &Submission::id) != m_submissions.end())
      {
        return;
      }

      const size_t at = below(m_submissions.size() + 1);
      m_submissions.insert(m_submissions.begin() + static_cast<ptrdiff_t>(at), { id, chance(0.85) });
      noteEdit(at, 1);
    }

    // A change of the batches' entries, which builds the kept part again
    void noteEdit(const size_t slot,
                  const int added)
    {
      if (slot < m_kept)
      {
        m_kept += static_cast<size_t>(added);
        ++m_rebuilds;
      }
    }

    void changeObject(const size_t kind,
                      const size_t slot)
    {
      Object& object = m_objects[static_cast<size_t>(m_submissions[slot].id)];

      switch (kind)
      {
        case 6:
          noteEdit(slot, -1);
          m_submissions.erase(m_submissions.begin() + static_cast<ptrdiff_t>(slot));
          return;
        case 7:
          object.views = randomViews();
          noteEdit(slot, 0);
          return;
        case 8: object.cutoff = chance(0.5) ? 0.5f : 0.0f; break;
        case 9: object.texture = static_cast<int>(below(g_textures.size())); break;
        case 10: object.specularMap = static_cast<int>(below(g_textures.size())); break;
        case 11: object.scrolls = !object.scrolls; break;
        default: break;
      }

      object.revision = ++m_revision;
    }

    // As Renderer3D::writeSubmissionSlots, after the lists are made
    void submit()
    {
      const auto count = static_cast<uint32_t>(m_submissions.size());

      m_tracedIndices.clear();
      m_list.clear();
      m_viewMasks.clear();
      m_keptTraced = 0;

      m_slotChanges.beginFrame(count);
      m_inputs.beginWrite(count);

      for (uint32_t slot = 0; slot < count; ++slot)
      {
        writeSlot(slot);
      }

      // A later submission of a batched object widens its mask for one frame
      if (m_widens && m_keptTraced > 0)
      {
        m_viewMasks[below(m_keptTraced)] |= ViewMask::fromBits(7);
      }
    }

    void writeSlot(const uint32_t slot)
    {
      const auto [id, inScene] = m_submissions[slot];
      Object& object = m_objects[static_cast<size_t>(id)];
      object.scrolled += object.scrolls ? 1 : 0;

      m_tracedIndices.push_back(inScene ? static_cast<uint32_t>(m_list.size()) : ~0u);

      if (inScene)
      {
        m_list.push_back(id);
        m_viewMasks.push_back(object.views);
        m_keptTraced += slot < m_kept ? 1 : 0;
      }

      // As Renderer3D::noteTracedSlot
      const vke::SlotState state { .revision = object.revision, .inScene = inScene };

      if (m_slotChanges.differs(slot, state))
      {
        m_inputs.noteChanged(slot, m_slotChanges.isInScene(slot) != inScene);
      }
      else if (object.scrolls)
      {
        m_inputs.noteScrolled(slot);
      }

      static_cast<void>(m_slotChanges.update(slot, state, object.scrolls));
    }

    void failAt(const Fault fault)
    {
      if (m_fault == fault)
      {
        ++m_totals.thrown;
        throw Thrown {};
      }
    }

    [[nodiscard]] const Object& objectAt(const uint32_t index) const
    {
      return m_objects[static_cast<size_t>(m_list[index])];
    }

    [[nodiscard]] uint32_t maskOf(const ViewMask views) const
    {
      return m_classes.getVisibility(views) | m_classes.getCasterBits(views);
    }

    // As Renderer3D::assignRayViewClasses and updateTracedInputs
    void updateInputs()
    {
      static_cast<void>(m_classes.assign(m_views, m_viewMasks, m_lights));

      if (const vke::RayInstanceBits bits = m_classes.getInstanceBits(); bits != m_bits)
      {
        m_bits = bits;
        m_bitsMoved = true;
      }

      const bool widened = m_widens && m_keptTraced > 0;

      forbidAllocations();
      m_inputs.update(
        { .tracedIndices = m_tracedIndices, .viewMasks = m_viewMasks, .keptTraced = m_keptTraced,
          .rebuilds = m_rebuilds, .classes = m_classes.getAnswerRevision(), .widened = widened },
        [this](const ViewMask views) {
          ++m_work.maskCalls;
          failAt(Fault::inputsMask);

          return maskOf(views);
        },
        [this](const size_t index) {
          ++m_work.cutoffCalls;
          failAt(Fault::inputsCutoff);

          return objectAt(static_cast<uint32_t>(index)).cutoff;
        });
      failAllocation(-1);

      bool matches = m_inputs.getInstanceMasks().size() == m_list.size();

      for (uint32_t i = 0; matches && i < m_list.size(); ++i)
      {
        matches = m_inputs.getInstanceMasks()[i] == maskOf(m_viewMasks[i]) &&
                  m_inputs.getAlphaCutoffs()[i] == objectAt(i).cutoff;
      }

      m_totals.inputMismatches += matches ? 0 : 1;
    }

    // Three at a time, as the pool's threads would take them
    auto parallel(const bool comparing)
    {
      return [this, comparing](const uint32_t count, auto&& body) {
        m_comparesAll = m_comparesAll || comparing;

        for (uint32_t begin = 0; begin < count; begin += 3)
        {
          if (comparing && begin > 0)
          {
            failAt(Fault::wholeCompare);
          }

          body(begin, std::min(begin + 3, count));
        }

        m_work.walked += comparing ? 0 : count;
      };
    }

    // As RayTracer::compareTracedObjects
    void compare()
    {
      const auto count = static_cast<uint32_t>(m_list.size());

      m_traced.beginFrame(count);

      if (std::exchange(m_bitsMoved, false))
      {
        m_traced.changeCasters();
        m_traced.changeInstances();
      }

      const bool moved = m_traced.hasGeometryMoved(m_geometry);
      const uint64_t reads = m_work.reads;
      m_comparesAll = false;
      const bool compares = m_traced.needsCompare(m_inputs.getVersion(), m_geometry);

      forbidAllocations();
      m_traced.compare({ .version = m_inputs.getVersion(), .geometry = m_geometry, .whole = m_inputs.isWhole(),
                         .changed = m_inputs.getChanged(), .scrolled = m_inputs.getScrolled() },
                       parallel(true), [&](const uint32_t i) {
        // Part way through a listed comparison; a range of a whole one does not throw, only what runs them
        if (!m_comparesAll && m_work.reads > reads)
        {
          failAt(Fault::listedCompare);
        }

        ++m_work.reads;
        const Object& object = objectAt(i);

        return TracedChanges::Input {
          .object = &object,
          .state = { object.revision, m_inputs.getInstanceMasks()[i], m_inputs.getAlphaCutoffs()[i] },
          .texture = &g_textures[static_cast<size_t>(object.texture)],
          .specularMap = &g_textures[static_cast<size_t>(object.specularMap)],
          .scrolls = object.scrolls,
          .always = moved
        };
      });

      failAllocation(-1);

      m_totals.listed += compares && !m_comparesAll ? 1 : 0;
      m_comparedVersion = m_inputs.getVersion();
      assignTextures();
    }

    void forbidAllocations() const
    {
      if (m_steady)
      {
        failAllocation(0);
      }
    }

    void assignTextures()
    {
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

      const uint64_t at = m_castersAt;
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

      m_castersAt = m_traced.getFrame();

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

      return { m_list[index], object.revision, m_geometry, maskOf(m_viewMasks[index]), object.cutoff, m_bits.lights };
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

      return { m_list[index], object.revision, m_geometry, maskOf(m_viewMasks[index]), object.cutoff, m_merged,
               m_bits.lights };
    }

    // As updateMeshInfos
    void writeMeshes(Copy& copy)
    {
      const auto count = static_cast<uint32_t>(m_list.size());

      if (std::max(count, 1u) > copy.meshes.size())
      {
        copy.meshes.assign(std::max(count, 1u) + 4, {});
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
    }

    // As RayTracer::prepare
    void prepare(Copy& copy,
                 const bool returnsEarly)
    {
      if (returnsEarly)
      {
        return;
      }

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
               const Fault fault,
               const bool returnsEarly)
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
        updateInputs();
        prepare(copy, returnsEarly);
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

      m_widens = false;

      for (size_t i = 0; i < 4 * m_copies.size(); ++i)
      {
        static_cast<void>(step(i));
      }

      for (size_t i = 0; i < 2 * m_copies.size(); ++i)
      {
        Work work = step(i);
        // Masks of what is not batched are asked for every frame
        work.maskCalls = 0;
        m_totals.busyStillFrames += work != Work {} ? 1 : 0;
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

  // Some indices change in every frame, their textures too, and every other frame compares only those, each listed
  // twice. Once the frame has begun nothing allocates, or an index could have its new state and not be listed.
  void checkListing()
  {
    constexpr uint32_t count = 100;
    TracedChanges traced;
    TextureSlots slots;
    slots.reserve(8);
    std::vector<const void*> textures;
    textures.reserve(8);

    const auto parallel = [](const uint32_t size, auto&& body) { body(0, size); };
    std::vector<uint32_t> listed;
    std::vector<uint32_t> scrolled;

    for (uint64_t frame = 1; frame <= 3 * TracedChanges::s_listedFrames; ++frame)
    {
      const auto changed = static_cast<uint32_t>(frame % (count / 10));
      const bool whole = frame % 2 == 0;
      uint64_t reads = 0;
      listed.clear();
      scrolled.clear();

      for (uint32_t i = 0; !whole && i < changed; ++i)
      {
        listed.insert(listed.end(), { i, i });
      }

      if (!whole)
      {
        scrolled = { count - 1, count - 1 };
      }

      traced.beginFrame(count);
      failAllocation(0);
      traced.compare({ .version = frame, .whole = whole, .changed = listed, .scrolled = scrolled }, parallel,
                     [&](const uint32_t i) {
        ++reads;

        return TracedChanges::Input { .state = { .revision = i < changed ? frame : 0 },
                                      .texture = &g_textures[i < changed ? 1 + frame % 2 : 0],
                                      .specularMap = &g_textures[0] };
      });
      static_cast<void>(traced.assignTextureSlots(slots, textures));
      failAllocation(-1);

      check(whole || frame == 1 || reads == listed.size(), "only the listed indices are read");

      std::vector<int> writes(count);
      traced.forEachMeshBehind(frame - 1, [&writes](const uint32_t i) { ++writes[i]; });
      check(std::ranges::all_of(writes, [](const int written) { return written <= 1; }), "an index is written once");
      check(std::all_of(writes.begin(), writes.begin() + changed, [](const int written) { return written == 1; }),
            "every changed index is written");
      check(whole || writes[count - 1] == 1, "a listed scroll is written");
      // The scrolled index is no caster, unless its texture's slot moved too
      const size_t scrolledOnly = !whole && !traced.isBehind(count - 1, frame - 1) ? 1 : 0;
      check(frame == 1 || traced.collectCastersChangedSince(frame - 1).size() ==
              static_cast<size_t>(std::ranges::count(writes, 1)) - scrolledOnly, "and given as a caster once");
    }
  }

  [[nodiscard]] bool answersAs(const vke::RayViewClasses& classes,
                               const uint64_t revision)
  {
    return classes.getAnswerRevision() == revision;
  }

  void checkAnswerRevision()
  {
    vke::RayViewClasses classes;
    const std::array views { ViewMask::fromBits(1), ViewMask::fromBits(2) };
    const std::array submissions { ViewMask::fromBits(2), ViewMask::all() };
    const std::array lights { ViewMask::fromBits(1) };

    static_cast<void>(classes.assign(views, submissions, lights));
    const uint64_t first = classes.getAnswerRevision();
    static_cast<void>(classes.assign(views, submissions, lights));
    check(answersAs(classes, first), "the same classes answer the same");

    static_cast<void>(classes.assign(views, submissions));
    const uint64_t noLights = classes.getAnswerRevision();
    check(noLights != first, "other light classes answer differently");

    static_cast<void>(classes.assign(std::span(views).first(1), submissions));
    check(!answersAs(classes, noLights), "other views answer differently");
  }

  // Whichever allocation of an assignment fails, the same one made again counts as another answer
  void checkThrownAssignment()
  {
    const std::array views { ViewMask::fromBits(1), ViewMask::fromBits(2) };
    const std::array submissions { ViewMask::fromBits(2), ViewMask::all() };
    const std::array lights { ViewMask::fromBits(1) };
    int thrown = 0;

    for (int after = 0; after < 20; ++after)
    {
      vke::RayViewClasses classes;
      static_cast<void>(classes.assign(std::span(views).first(1), submissions));
      const uint64_t before = classes.getAnswerRevision();

      try
      {
        failAllocation(after);
        static_cast<void>(classes.assign(views, submissions, lights));
      }
      catch (const std::bad_alloc&)
      {
        ++thrown;
      }

      failAllocation(-1);
      static_cast<void>(classes.assign(views, submissions, lights));
      check(!answersAs(classes, before), "an assignment that threw is not taken for the last answer");
    }

    check(thrown > 3, "assignments threw");
  }

  constexpr int s_mover = 999;
  constexpr int s_scroller = 998;

  void checkMover(Scene& scene,
                  const uint64_t masks,
                  const std::string& name)
  {
    const size_t copies = scene.getCopyCount();

    scene.move(s_mover);
    Work moved;

    for (size_t i = 0; i < copies; ++i)
    {
      moved = moved + scene.step(i);
    }

    moved.walked = 0;
    check(moved == Work { .reads = 1, .maskCalls = copies * masks, .cutoffCalls = 1, .meshWrites = copies,
                          .instanceWrites = copies, .casters = 1 },
          name + "one moved object is read once and written once per copy");

    for (size_t i = 0; i < 4 * copies; ++i)
    {
      // Both lists of changed indices have grown by now
      scene.setSteady(i >= 2);

      scene.move(s_mover);
      const Work work = scene.step(i);

      // Its index is in the list of every frame the copy is behind, and written once
      check(work.walked <= copies + 1, name + "a mover's frame walks the lists alone");

      Work counted = work;
      counted.walked = 0;
      check(counted == Work { .reads = 1, .maskCalls = masks, .cutoffCalls = 1, .meshWrites = 1, .instanceWrites = 1,
                              .casters = 1 },
            name + "a mover is one read and one write");
    }
  }

  void checkScroller(Scene& scene,
                     const uint64_t masks,
                     const std::string& name)
  {
    const size_t copies = scene.getCopyCount();

    scene.setSteady(false);
    scene.scroll(s_scroller);

    for (size_t i = 0; i < 2 * copies; ++i)
    {
      static_cast<void>(scene.step(i));
    }

    for (size_t i = 0; i < 4 * copies; ++i)
    {
      // And both of scrolled ones
      scene.setSteady(i >= 2);
      check(scene.step(i) == Work { .maskCalls = masks, .meshWrites = 1 },
            name + "a scroller is one mesh info, no instance and no caster");

      scene.move(s_mover);
      Work both = scene.step(i + 1);
      both.walked = 0;
      // The scroll of the frame before and the move reach this copy
      check(both == Work { .reads = 1, .maskCalls = masks, .cutoffCalls = 1, .meshWrites = 2, .instanceWrites = 1,
                           .casters = 1 },
            name + "a mover and a scroller cost their own");

      static_cast<void>(scene.step(i + 2));
      static_cast<void>(scene.step(i));
    }
  }

  // What the frames after changes cost among many objects, all but the last few of them batched
  void checkCounts(const size_t batched)
  {
    constexpr size_t count = 1000;
    const std::string name = std::to_string(batched) + " batched: ";
    const uint64_t masks = count - batched;
    Totals totals;
    Scene scene(2, totals);
    scene.addObjects(count, count, batched);

    for (size_t i = 0; i < 2 * scene.getCopyCount(); ++i)
    {
      static_cast<void>(scene.step(i));
    }

    check(scene.step(0) == Work { .maskCalls = masks }, name + "a still frame reads and writes nothing");

    checkMover(scene, masks, name);
    checkScroller(scene, masks, name);
    scene.setSteady(false);

    for (int i = 0; i < 500; ++i)
    {
      scene.move(i);
    }

    check(scene.step(0).reads == count, name + "many changes compare them all");
    check(totals.mismatches == 0 && totals.casterMismatches == 0 && totals.inputMismatches == 0,
          name + "every copy equals one written from nothing");
  }

  // A copy written as far back as the lists go, or just past them, gets the change made right after it was written
  void checkBehind()
  {
    for (uint64_t behind = TracedChanges::s_listedFrames - 1; behind <= TracedChanges::s_listedFrames + 2; ++behind)
    {
      Totals totals;
      Scene scene(2, totals);
      scene.addObjects(40, 40, 0);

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
      Scene scene(seed, totals);
      scene.addObjects(seed % 4 == 0 ? 80 : 24, seed % 4 == 0 ? 60 : 8, seed % 4 == 0 ? 40 : 4);
      scene.run(400);
    }

    std::cout << totals.listed << " listed comparisons, " << totals.skipped << " frames not traced, " << totals.thrown
              << " thrown, " << totals.longBehind << " copies past the lists, " << totals.overflows
              << " overflowing, " << totals.mismatches << " mismatches\n";

    check(totals.mismatches == 0, "every copy equals one written from nothing, texture slots included");
    check(totals.inputMismatches == 0, "the masks and cutoffs equal ones made from nothing");
    check(totals.casterMismatches == 0, "the casters given keep the shadow set's side whole");
    check(totals.busyStillFrames == 0, "a still frame reads no object and writes nothing");
    check(totals.listed > 3000 && totals.changedCasters > 1000 && totals.skipped > 1000 && totals.thrown > 1000 &&
          totals.longBehind > 100 && totals.overflows > 100,
          "the scenes change in part, skip frames, throw, fall behind and fill the texture array");
  }

} // namespace

int main()
{
  checkCount();
  checkListing();
  checkAnswerRevision();
  checkThrownAssignment();
  checkCounts(0);
  checkCounts(990);
  checkBehind();
  checkRandomScenes();

  std::cout << g_checks - g_failures << '/' << g_checks << " checks passed\n";

  return g_failures == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
