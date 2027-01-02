// Headless checks of what lets the renderer skip unchanged objects: utilities/Revision.h and ChangeMarks.h,
// renderer3D/SlotChanges.h and SlotVisits.h, the last two against a table that computes every slot every frame, and that
// every setter of RenderObject raises its revision. No engine, no GPU: ctest runs this.
#include "components/renderingManager/renderer3D/SlotChanges.h"
#include "components/renderingManager/renderer3D/SlotVisits.h"
#include "utilities/ChangeMarks.h"
#include "utilities/Revision.h"
#include "utilities/TextureScroll.h"
#include <glm/gtc/matrix_transform.hpp>
#include <algorithm>
#include <array>
#include <atomic>
#include <barrier>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <iostream>
#include <iterator>
#include <limits>
#include <memory>
#include <random>
#include <string>
#include <thread>
#include <unordered_set>
#include <vector>

namespace {

  int g_checks = 0;
  int g_failures = 0;

  void check(const bool condition,
             const std::string& name)
  {
    ++g_checks;

    // Only the first few, as one mistake in the simulation fails it in frame after frame
    if (!condition && ++g_failures <= 20)
    {
      std::cout << "FAIL: " << name << '\n';
    }
  }

  void checkRevision()
  {
    vke::Revision first;
    const vke::Revision second;
    float value = 1.0f;
    const uint64_t created = first.get();

    check(created != 0 && second.get() != 0 && created != second.get(), "no two revisions share a value, nor 0");
    check(!first.assign(value, 1.0f) && first.get() == created, "an equal value is no change");
    check(first.assign(value, 2.0f) && value == 2.0f && first.get() != created && first.get() != second.get(),
          "a different value is a new state");

    const float notANumber = std::numeric_limits<float>::quiet_NaN();
    check(first.assign(value, notANumber) && first.assign(value, notANumber), "a NaN always counts as a change");
  }

  // A frame of count slots with the revisions 1, 2 and so on; returns how many were computed again
  uint32_t frameOf(vke::SlotChanges& changes,
                   const uint32_t count)
  {
    changes.beginFrame(count);
    uint32_t computed = 0;

    for (uint32_t slot = 0; slot < count; ++slot)
    {
      computed += changes.update(slot, { .revision = slot + 1 }, false) ? 1 : 0;
    }

    if (computed > 0)
    {
      changes.noteChange();
    }

    return computed;
  }

  void checkWatermarks()
  {
    vke::SlotChanges changes;

    check(frameOf(changes, 3) == 3 && changes.getFrame() == 1, "the first frame computes every slot");
    check(changes.isBehind(2, 0) && changes.isMotionBehind(2, 0), "a copy never written is behind");
    check(frameOf(changes, 3) == 0 && !changes.changedSince(1), "a still frame computes nothing");
    check(changes.isBehind(0, 0) && !changes.isBehind(0, 1), "each copy catches up once");

    check(frameOf(changes, 1) == 0 && changes.changedSince(2), "a smaller count is a change");
    check(frameOf(changes, 3) == 2 && changes.isBehind(2, 3) && !changes.isBehind(0, 3),
          "a slot that returns has changed");

    using vke::PipelineType;

    const std::array<vke::SlotState, 4> states { {
      { .revision = 1, .pickId = 1 },
      { .revision = 1, .pickId = 1, .pipelineType = PipelineType::cubeMap },
      { .revision = 1, .pickId = 1, .pipelineType = PipelineType::cubeMap, .inScene = true },
      { .revision = 1, .pickId = 1, .pipelineType = PipelineType::cubeMap, .inScene = true, .hasLevels = true }
    } };

    for (const vke::SlotState& state : states)
    {
      changes.beginFrame(3);
      const bool changed = changes.update(0, state, false);
      check(changed && !changes.update(0, state, false), "each part of the state counts");
    }

    changes.beginFrame(3);
    check(changes.update(0, states.back(), true), "a slot can be computed again whatever its state");
    check(!changes.differs(0, states.back()) && changes.differs(0, states.front()), "a state that only scrolls is equal");
    check(changes.isInScene(0), "the slot's scene membership");
  }

  // Whether the last take took exactly these slots, and isTaken says so of each slot
  bool isTakenAre(const vke::SlotChanges& changes,
                  const std::vector<uint32_t>& slots)
  {
    bool bits = true;

    for (uint32_t slot = 0; slot < changes.getCount(); ++slot)
    {
      bits = bits && changes.isTaken(slot) == std::ranges::binary_search(slots, slot);
    }

    return bits && std::ranges::equal(changes.getTaken(), slots);
  }

  void checkTaken()
  {
    vke::SlotChanges changes;

    changes.beginFrame(130);
    changes.take();
    check(changes.getCount() == 130 && changes.getTaken().size() == 130 && changes.getTakenSince() == 0,
          "new slots are marked");

    changes.beginFrame(130);
    changes.take();
    check(isTakenAre(changes, {}) && changes.getTakenSince() == 1 && !changes.isAllTaken(), "a take forgets");

    changes.beginFrame(130);
    changes.markSlot(129);
    changes.markSlot(3);
    changes.noteMarked();
    check(changes.changedSince(2), "a marked slot is a change");

    // A frame that threw before the take
    changes.beginFrame(130);
    changes.markSlot(64);
    changes.take();
    check(isTakenAre(changes, { 3, 64, 129 }) && changes.getTakenSince() == 2,
          "the marks of frames without a take stay");

    changes.beginFrame(100);
    changes.take();
    check(isTakenAre(changes, {}) && changes.changedSince(4), "fewer slots are a change of none of the rest");

    changes.beginFrame(102);
    changes.take();
    check(isTakenAre(changes, { 100, 101 }), "a slot that returns is marked");

    changes.beginFrame(102);
    changes.noteChange();
    check(changes.changedSince(6), "a change of no known slot is one");
    changes.take();
    check(changes.isAllTaken(), "a change of no known slot takes all");
    changes.beginFrame(102);
    changes.take();
    check(!changes.isAllTaken(), "only once");
  }

  void checkBoxes()
  {
    const vke::AABB box { glm::vec3(0.0f), glm::vec3(1.0f) };
    vke::AABB other = box;
    check(!vke::isAnotherBox(box, other) && !vke::isAnotherBox({}, {}), "an equal box is no other one");
    other.max.y = 2.0f;
    check(vke::isAnotherBox(box, other), "a larger box is another one");
    other = box;
    other.min.z = std::numeric_limits<float>::quiet_NaN();
    check(vke::isAnotherBox(box, other) && vke::isAnotherBox(other, other), "a NaN always is another box");
  }

  void checkContent()
  {
    vke::SlotChanges changes;
    const std::array<int, 2> things {};
    vke::SlotContent content { .object = &things[0], .model = &things[0], .material = &things[0] };

    changes.beginFrame(1);
    check(changes.replaceContent(0, content) && !changes.replaceContent(0, content), "equal content is kept");

    const std::array<void (*)(vke::SlotContent&, const int*), 7> edits { {
      [](vke::SlotContent& edited, const int* other) { edited.object = other; },
      [](vke::SlotContent& edited, const int* other) { edited.model = other; },
      [](vke::SlotContent& edited, const int* other) { edited.material = other; },
      [](vke::SlotContent& edited, const int*) { edited.variant = 1; },
      [](vke::SlotContent& edited, const int*) { edited.alphaCutoff = 0.5f; },
      [](vke::SlotContent& edited, const int*) { edited.cullsBack = true; },
      [](vke::SlotContent& edited, const int*) { edited.inScene = true; }
    } };

    for (const auto edit : edits)
    {
      edit(content, &things[1]);
      check(changes.replaceContent(0, content), "each part of the content counts");
    }

    changes.beginFrame(0);
    changes.beginFrame(1);
    check(changes.replaceContent(0, content), "a slot that returns holds nothing");
  }

  // Neighbours of one word marked by different threads at once, many times over
  template <typename Taken>
  void checkMarksFromThreads(vke::ChangeMarks& marks,
                             const Taken& taken)
  {
    constexpr size_t threadCount = 4;
    constexpr int rounds = 2000;
    std::barrier sync(static_cast<std::ptrdiff_t>(threadCount + 1));
    std::vector<std::thread> threads;

    for (size_t thread = 0; thread < threadCount; ++thread)
    {
      threads.emplace_back([&marks, &sync, thread] {
        for (int round = 0; round < rounds; ++round)
        {
          sync.arrive_and_wait();

          // Some past the end
          for (size_t index = thread; index < 1100; index += threadCount)
          {
            marks.mark(index);
          }

          sync.arrive_and_wait();
        }
      });
    }

    bool complete = true;

    for (int round = 0; round < rounds; ++round)
    {
      sync.arrive_and_wait();
      sync.arrive_and_wait();

      const std::vector<size_t> all = taken();
      complete = complete && all.size() == 1000 && all.front() == 0 && all.back() == 999;
    }

    for (std::thread& thread : threads)
    {
      thread.join();
    }

    check(complete, "marks from several threads are all there");
  }

  void checkMarks()
  {
    vke::ChangeMarks marks;
    const auto taken = [&marks] {
      std::vector<size_t> indices;

      for (size_t word = 0; word < vke::ChangeMarks::wordsFor(marks.size()) + 1; ++word)
      {
        for (uint64_t bits = marks.takeWord(word); bits != 0; bits &= bits - 1)
        {
          indices.push_back(word * vke::ChangeMarks::s_wordBits + static_cast<size_t>(std::countr_zero(bits)));
        }
      }

      return indices;
    };

    marks.mark(0);
    check(taken().empty(), "nothing is marked before there is room");

    marks.resize(130);

    for (const size_t index : { 129u, 0u, 64u, 63u, 0u, 130u, 100000u })
    {
      marks.mark(index);
    }

    check(taken() == std::vector<size_t> { 0, 63, 64, 129 }, "marks are taken ascending, none past the end");
    check(taken().empty(), "taking clears");

    marks.mark(3);
    marks.mark(70);
    marks.mark(129);
    marks.resize(70);
    marks.mark(70);
    marks.resize(1000);
    check(taken() == std::vector<size_t> { 3 }, "a smaller size forgets the marks past it, and growing keeps the rest");

    marks.mark(5);
    marks.mark(999);
    marks.resize(64);
    marks.resize(1000);
    check(taken() == std::vector<size_t> { 5 }, "also from a word boundary");

    checkMarksFromThreads(marks, taken);
  }

  void checkMarkedRevision()
  {
    const auto marks = std::make_shared<vke::ChangeMarks>();
    marks->resize(8);

    vke::MarkedRevision revision;
    float value = 1.0f;
    const uint64_t created = revision.get();

    check(revision.assign(value, 2.0f) && revision.get() != created && value == 2.0f, "a change without a tracker");
    check(!revision.isTracked(1), "tracked by none until told");

    revision.track(marks, 3, 1);
    check(revision.isTracked(1) && !revision.isTracked(2), "tracked by the epoch it was told");
    check(!revision.assign(value, 2.0f) && marks->takeWord(0) == 0, "an equal value marks nothing");
    check(revision.assign(value, 3.0f) && marks->takeWord(0) == 8, "a change marks the told index");

    const uint64_t before = revision.get();
    revision.advance();
    check(revision.get() != before && marks->takeWord(0) == 8, "a change without a field marks the told index");

    revision.track(marks, 20, 2);
    check(revision.assign(value, 4.0f) && marks->takeWord(0) == 0, "a stale index past the end is ignored");
  }

  // A write of kept slots alone, whose objects are the first ones
  uint32_t writeKept(vke::SlotVisits& visits,
                     const std::vector<vke::MarkedRevision>& objects,
                     const uint32_t kept,
                     const uint64_t sceneFrame)
  {
    visits.begin({ .slots = kept, .kept = kept, .rebuilds = kept, .sceneFrame = sceneFrame, .velocity = true });

    for (uint32_t i = 0; i < visits.getCount(); ++i)
    {
      visits.finishSlot(visits.getSlot(i), objects[visits.getSlot(i)], false, false);
    }

    visits.commit();

    return visits.getCount();
  }

  // An object that left the batches may be changed at any time, also while their slots outgrow the marks it has
  void checkGrowingBesideADroppedObject()
  {
    vke::SlotVisits visits;
    vke::MarkedRevision dropped;
    std::vector<vke::MarkedRevision> objects(20000);
    std::atomic<bool> stop { false };
    std::atomic<uint32_t> changes { 0 };

    visits.begin({ .slots = 1, .kept = 1, .rebuilds = 1, .sceneFrame = 1 });
    visits.finishSlot(0, dropped, false, false);
    visits.commit();

    std::thread changing([&dropped, &stop, &changes] {
      uint32_t value = 0;

      while (!stop)
      {
        static_cast<void>(dropped.assign(value, value + 1));
        ++changes;
      }
    });

    while (changes == 0)
    {
      std::this_thread::yield();
    }

    uint64_t sceneFrame = 1;

    for (uint32_t kept = 2; kept <= objects.size(); kept += kept / 2)
    {
      check(writeKept(visits, objects, kept, ++sceneFrame) == kept, "a rebuild visits every slot");
    }

    stop = true;
    changing.join();

    const uint32_t kept = 10000;
    static_cast<void>(writeKept(visits, objects, kept, ++sceneFrame));
    static_cast<void>(writeKept(visits, objects, kept, ++sceneFrame));
    static_cast<void>(writeKept(visits, objects, kept, ++sceneFrame));
    check(writeKept(visits, objects, kept, ++sceneFrame) == 0, "nothing is left to visit");

    // The thread rarely meets the moment the marks grow, but only marks that were resized get to hear of this
    uint32_t last = 0;
    static_cast<void>(dropped.assign(last, 1u));
    check(writeKept(visits, objects, kept, ++sceneFrame) == 0, "a dropped object keeps the marks it was told of");

    float value = 0.0f;
    objects[kept - 1].assign(value, 1.0f);
    check(writeKept(visits, objects, kept, ++sceneFrame) == 1, "an object marks the marks the batches grew to");
  }

  // The write that grows the marks still knows the objects that were kept, and passed over, before it
  void checkHistoryAcrossGrowth()
  {
    vke::SlotVisits visits;
    const std::vector<vke::MarkedRevision> objects(1000);
    vke::TransformHistory history;
    const glm::mat4 model(1.0f);

    static_cast<void>(writeKept(visits, objects, 1, 1));
    static_cast<void>(history.advance(model, 1));
    static_cast<void>(writeKept(visits, objects, 1, 2));
    static_cast<void>(history.advance(model, 2));
    static_cast<void>(writeKept(visits, objects, 1, 3));

    visits.begin({ .slots = 1000, .kept = 1000, .rebuilds = 1000, .sceneFrame = 4, .velocity = true });
    visits.keepHistory(objects[0], history);
    check(history.frame == 3, "a slot passed over before the marks grew was at rest");
  }

  void checkRestUntil()
  {
    const glm::mat4 model(2.0f);
    vke::TransformHistory history;

    history.restUntil(4);
    check(!history.rest(5), "a history never advanced does not rest");

    static_cast<void>(history.advance(model, 1));
    history.restUntil(8);
    check(history.rest(9), "a history at rest counts the frames it was not told of");

    static_cast<void>(history.advance(glm::mat4(1.0f), 10));
    history.restUntil(20);
    check(history.advance(glm::mat4(3.0f), 21) == glm::mat4(3.0f), "a moving one does not, and the gap stays one");
  }

  void checkLevelScales()
  {
    vke::LevelScales scales;

    scales.resize(4);
    check(scales.getCount() == 0 && scales.get(3) < 0.0f, "a new slot has no levels");

    scales.set(1, 1.0f);
    scales.set(1, 2.0f);
    scales.set(3, 0.0f);
    check(scales.getCount() == 2, "each slot with levels counts once");

    scales.set(1, -1.0f);
    scales.set(1, -1.0f);
    check(scales.getCount() == 1, "and no longer once it has none");

    scales.resize(2);
    scales.resize(4);
    check(scales.getCount() == 0 && scales.get(3) < 0.0f, "nor when the slot goes");
  }

  struct Object {
    vke::MarkedRevision revision;
    glm::mat4 model { 1.0f };
    float value = 0.0f;
    glm::vec2 scrollSpeed { 0.0f };
    size_t mesh = 0; // Which of the meshes it has, for good
    vke::TextureScroll scroll;
    vke::TransformHistory history;
    // Advanced as by a renderer that looks at every submission
    vke::TextureScroll controlScroll;
    vke::TransformHistory control;
  };

  // What the object table holds of a slot, without padding so that it can be compared bit for bit
  struct Entry {
    glm::mat4 model { -1.0f };
    glm::vec4 transform { -1.0f };
    float value = -1.0f;
    uint32_t pickId = 0;
    uint32_t pipelineType = 0;
    uint32_t hasLevels = 0;
  };

  static_assert(sizeof(Entry) == 96);

  template <typename T>
  [[nodiscard]] bool sameBits(const T& a,
                              const T& b)
  {
    return std::memcmp(&a, &b, sizeof(T)) == 0;
  }

  struct Submission {
    std::shared_ptr<Object> object;
    vke::PipelineType pipelineType = vke::PipelineType::object;
    bool pickable = false;
  };

  constexpr size_t s_capacity = 200;

  struct Copy {
    std::vector<Entry> entries = std::vector<Entry>(s_capacity);
    std::vector<glm::mat4> previous = std::vector<glm::mat4>(s_capacity, glm::mat4(-1.0f));
    uint64_t entriesWrittenAt = 0;
    uint64_t previousWrittenAt = 0;
  };

  // A retained batch and the submissions after it, written as Renderer3D writes them, beside a reference that computes
  // every slot every time
  class Simulation {
  public:
    Simulation(const size_t batched,
               const size_t copies)
      : m_copies(copies)
    {
      for (size_t i = 0; i < batched; ++i)
      {
        m_batch.push_back({ makeObject() });
      }
    }

    // A frame that renders no view: submissions are finished, nothing is written
    void skipFrame()
    {
      finish();
      ++m_sceneFrame;
    }

    // Returns how many slots it visited. A frame that throws does so after visiting throwAfter of them.
    uint32_t frame(const bool velocity,
                   const uint32_t throwAfter = std::numeric_limits<uint32_t>::max())
    {
      finish();
      ++m_sceneFrame;
      m_current = (m_current + 1) % m_copies.size();
      Copy& copy = m_copies[m_current];
      const auto count = static_cast<uint32_t>(m_slots.size());

      if (!velocity)
      {
        releasePrevious();
      }

      beginWrite(copy, velocity);

      const uint32_t visits = m_visits.getCount();
      uint32_t ascending = 0;
      bool replaced = false;

      for (uint32_t i = 0; i < std::min(visits, throwAfter); ++i)
      {
        const uint32_t slot = m_visits.getSlot(i);
        check(slot < count && slot >= ascending, "slots are visited once, ascending" + at());
        ascending = slot + 1;
        replaced = write(slot, copy, velocity) || replaced;
      }

      if (throwAfter <= visits)
      {
        return throwAfter;
      }

      // Once for what was written, as a range does, so that a write that throws does not say it
      if (replaced)
      {
        m_changes.noteChange();
      }

      m_visits.commit();
      copy.entriesWrittenAt = m_changes.getFrame();
      copy.previousWrittenAt = velocity ? m_changes.getFrame() : 0;

      // Other entries follow the submissions' in the table
      std::fill(copy.entries.begin() + count, copy.entries.end(), Entry {});
      std::fill(copy.previous.begin() + count, copy.previous.end(), glm::mat4(-1.0f));

      list();
      compare(copy, velocity);

      return visits;
    }

    // The part of Renderer3D::writeSubmissionSlots before the slots are written
    void beginWrite(const Copy& copy,
                    const bool velocity)
    {
      const auto count = static_cast<uint32_t>(m_slots.size());

      m_changes.beginFrame(count);
      m_cache.resize(count);
      m_scales.resize(count);

      // Renderer3D::writeSubmissionSlots
      if (m_visits.isUnfinished())
      {
        m_changes.noteChange();
      }

      m_visits.begin({
        .slots = count,
        .kept = m_kept,
        .rebuilds = m_rebuilds,
        .levels = m_levelsEnabled ? m_levelChanges + 1 : 0,
        .sceneFrame = m_sceneFrame,
        .copy = static_cast<uint32_t>(m_current),
        .newCopy = copy.entriesWrittenAt == 0 || (velocity && copy.previousWrittenAt == 0),
        .duplicates = hasDuplicates(),
        .velocity = velocity
      });
    }

    // What a thrown write did to the reference's scrolls, so that it goes on as the written objects do
    void frameThatThrows(const uint32_t throwAfter)
    {
      // Without velocity, as which histories a thrown frame got to is a matter of chance
      const uint32_t visited = frame(false, throwAfter);

      for (uint32_t i = 0; i < visited; ++i)
      {
        Object& object = *m_slots[m_visits.getSlot(i)].object;
        object.controlScroll = object.scroll;
      }
    }

    // As an outline's entry, written after the submissions'
    void outline(const size_t index)
    {
      Object& object = *m_batch[index % m_batch.size()].object;

      check(sameBits(object.history.advance(object.model, m_sceneFrame),
                     object.control.advance(object.model, m_sceneFrame)), "an outline's previous model" + at());
    }

    void move(Object& object,
              const float x)
    {
      object.revision.assign(object.model, glm::translate(glm::mat4(1.0f), glm::vec3(x, 0.0f, 0.0f)));
    }

    void scroll(Object& object,
                const float speed)
    {
      object.revision.assign(object.scrollSpeed, glm::vec2(speed, 0.0f));
    }

    [[nodiscard]] Object& batched(const size_t index) { return *m_batch[index % m_batch.size()].object; }

    [[nodiscard]] uint64_t getListings() const { return m_listings; }

    void showBatch(const bool shown) { m_shown = shown; }

    void setPicking(const bool picking) { m_picking = picking; }

    void enableLevels(const bool enabled) { m_levelsEnabled = enabled; }

    void setMeshLevels(const size_t mesh,
                       const bool levels)
    {
      if (m_meshes[mesh % m_meshes.size()] != levels)
      {
        m_meshes[mesh % m_meshes.size()] = levels;
        ++m_levelChanges;
      }
    }

    // From the batch to a submission of its own, or back again
    void moveBetweenLists(const size_t index)
    {
      if (m_others.empty() || (index % 2 == 0 && m_batch.size() > 1 && m_others.size() < 8))
      {
        const size_t from = index % m_batch.size();
        m_others.push_back(m_batch[from]);
        m_batch.erase(m_batch.begin() + static_cast<std::ptrdiff_t>(from));
      }
      else
      {
        m_batch.push_back(m_others.back());
        m_others.pop_back();
      }

      ++m_edits;
    }

    // Another pipeline for one of the batch, so that its slot holds something else
    void changePipeline(const size_t index)
    {
      vke::PipelineType& pipelineType = m_batch[index % m_batch.size()].pipelineType;
      pipelineType = pipelineType == vke::PipelineType::object ? vke::PipelineType::texturedPlane
                                                              : vke::PipelineType::object;
      ++m_edits;
    }

    void editBatch(std::mt19937& random)
    {
      const auto pick = [&random](const size_t bound) { return static_cast<size_t>(random() % bound); };
      const size_t index = pick(m_batch.size());
      const auto where = m_batch.begin() + static_cast<std::ptrdiff_t>(index);
      ++m_edits;

      switch (pick(6))
      {
        case 0:
          if (m_batch.size() < s_capacity - 16)
          {
            m_batch.insert(where, { makeObject() });
          }
          break;
        case 1:
          // Down to sizes of less than a word of marks, and up again
          m_batch.resize(pick(8) == 0 ? 1 + pick(m_batch.size()) : m_batch.size());

          if (m_batch.size() > 1)
          {
            m_batch.erase(m_batch.begin() + static_cast<std::ptrdiff_t>(index % m_batch.size()));
          }
          break;
        case 2:
          std::swap(m_batch[index], m_batch[pick(m_batch.size())]);
          break;
        case 3:
          // Deleted, and another in its place, maybe at its address
          m_batch[index].object.reset();
          m_batch[index].object = makeObject();
          break;
        case 4:
          m_batch[index].pickable = !m_batch[index].pickable;
          break;
        default:
          m_batch[index].pipelineType = pick(2) == 0 ? vke::PipelineType::object : vke::PipelineType::cubeMap;
          break;
      }
    }

    void editOthers(std::mt19937& random)
    {
      const auto pick = [&random](const size_t bound) { return static_cast<size_t>(random() % bound); };

      if (m_others.size() < 8 && pick(2) == 0)
      {
        // Sometimes an object the batch has, which is then behind two slots
        m_others.push_back({ pick(4) == 0 ? m_batch[pick(m_batch.size())].object : makeObject() });
      }
      else if (!m_others.empty())
      {
        m_others.erase(m_others.begin() + static_cast<std::ptrdiff_t>(pick(m_others.size())));
      }
    }

    // So that the frames do not stay ones that visit every slot
    void removeDuplicates()
    {
      std::erase_if(m_others, [this](const Submission& other) {
        return std::ranges::any_of(m_batch, [&other](const Submission& submission) {
          return submission.object == other.object;
        });
      });
    }

    // A buffer made again, of the entries or of the previous models alone
    void replace(std::mt19937& random)
    {
      Copy& copy = m_copies[random() % m_copies.size()];

      if (random() % 2 == 0)
      {
        copy = Copy {};
      }
      else
      {
        std::ranges::fill(copy.previous, glm::mat4(-1.0f));
        copy.previousWrittenAt = 0;
      }
    }

  private:
    [[nodiscard]] std::shared_ptr<Object> makeObject()
    {
      auto object = std::make_shared<Object>();
      object->mesh = m_made++ % m_meshes.size();

      return object;
    }

    [[nodiscard]] std::string at() const { return " in frame " + std::to_string(m_sceneFrame); }

    // As SubmittedObjects::finish: the batch leads, and is built again when it or picking changed
    void finish()
    {
      const std::array<uint64_t, 3> built { m_shown ? m_edits : 0, m_shown ? 1u : 0u, m_shown && m_picking ? 1u : 0u };

      if (built != m_built)
      {
        m_built = built;
        ++m_rebuilds;
      }

      m_slots.clear();

      if (m_shown)
      {
        m_slots = m_batch;
      }

      m_kept = static_cast<uint32_t>(m_slots.size());
      m_slots.insert(m_slots.end(), m_others.begin(), m_others.end());
    }

    [[nodiscard]] bool hasDuplicates() const
    {
      std::unordered_set<const Object*> seen;

      return std::ranges::any_of(m_slots, [&seen](const Submission& submission) {
        return !seen.insert(submission.object.get()).second;
      });
    }

    [[nodiscard]] uint32_t pickIdOf(const uint32_t slot) const
    {
      return m_picking && m_slots[slot].pickable ? slot + 1 : 0;
    }

    [[nodiscard]] bool hasLevels(const Object& object) const { return m_levelsEnabled && m_meshes[object.mesh]; }

    [[nodiscard]] Entry entryOf(const uint32_t slot,
                                const vke::TextureScroll& scroll) const
    {
      const Submission& submission = m_slots[slot];
      const Object& object = *submission.object;

      return { object.model, vke::packTextureTransform({ 1.0f, 1.0f }, { 0.0f, 0.0f }, scroll.offset), object.value,
               pickIdOf(slot), static_cast<uint32_t>(submission.pipelineType), hasLevels(object) ? 1u : 0u };
    }

    void releasePrevious()
    {
      for (Copy& copy : m_copies)
      {
        std::ranges::fill(copy.previous, glm::mat4(-1.0f));
        copy.previousWrittenAt = 0;
      }
    }

    [[nodiscard]] double time() const { return static_cast<double>(m_sceneFrame) * 0.125; }

    // Renderer3D::writeSubmissionSlot
    [[nodiscard]] bool write(const uint32_t slot,
               Copy& copy,
               const bool velocity)
    {
      bool replaced = false;
      Object& object = *m_slots[slot].object;

      const vke::SlotState state { .revision = object.revision.get(), .pickId = pickIdOf(slot),
                                   .pipelineType = m_slots[slot].pipelineType, .hasLevels = hasLevels(object) };
      const bool scrolls = object.scrollSpeed != glm::vec2(0.0f);
      const bool changed = m_changes.update(slot, state, scrolls);

      if (changed)
      {
        object.scroll.advance(object.scrollSpeed, time());
        m_cache[slot] = entryOf(slot, object.scroll);
        m_scales.set(slot, state.hasLevels ? 1.0f : -1.0f);

        // Renderer3D::recomputeSlot
        replaced = m_changes.replaceContent(slot, contentOf(slot));
      }

      if (m_changes.isBehind(slot, copy.entriesWrittenAt))
      {
        copy.entries[slot] = m_cache[slot];
      }

      bool moved = false;

      if (velocity)
      {
        m_visits.keepHistory(object.revision, object.history);
        moved = m_changes.writePreviousModel(slot, changed, object.history, object.model, m_sceneFrame,
                                             copy.previousWrittenAt, copy.previous[slot]);
      }

      m_visits.finishSlot(slot, object.revision, changed, scrolls || moved);

      return replaced;
    }

    [[nodiscard]] vke::SlotContent contentOf(const uint32_t slot) const
    {
      const Object& object = *m_slots[slot].object;

      return { .object = &object, .model = &m_meshes[object.mesh],
               .variant = static_cast<uint32_t>(m_slots[slot].pipelineType) };
    }

    // A list kept until something it holds changes, as the renderer keeps its sorted candidates
    void list()
    {
      if (!m_changes.changedSince(m_listedAt))
      {
        return;
      }

      m_listed.clear();

      for (uint32_t slot = 0; slot < m_slots.size(); ++slot)
      {
        m_listed.push_back(contentOf(slot));
      }

      ++m_listings;
      m_listedAt = m_changes.getFrame();
    }

    void compare(const Copy& copy,
                 const bool velocity)
    {
      uint32_t withLevels = 0;
      check(m_listed.size() == m_slots.size(), "the kept list's length" + at());

      for (uint32_t slot = 0; slot < m_slots.size(); ++slot)
      {
        Object& object = *m_slots[slot].object;
        object.controlScroll.advance(object.scrollSpeed, time());

        const Entry expected = entryOf(slot, object.controlScroll);
        check(sameBits(copy.entries[slot], expected), "an entry, slot " + std::to_string(slot) + at());
        check(sameBits(m_cache[slot], expected), "a kept value" + at());
        check(slot >= m_listed.size() || m_listed[slot] == contentOf(slot), "the kept list" + at());
        check((m_scales.get(slot) >= 0.0f) == hasLevels(object), "a kept level scale" + at());
        withLevels += hasLevels(object) ? 1 : 0;

        if (velocity)
        {
          const glm::mat4 previous = object.control.advance(object.model, m_sceneFrame);
          check(sameBits(copy.previous[slot], previous), "a previous model, slot " + std::to_string(slot) + at());
        }
      }

      check(m_scales.getCount() == withLevels, "the number of slots with levels" + at());
    }

    vke::SlotChanges m_changes;
    vke::SlotVisits m_visits;
    vke::LevelScales m_scales;
    std::vector<Submission> m_batch;
    std::vector<Submission> m_others;
    std::vector<Submission> m_slots; // The frame's
    std::vector<Entry> m_cache;
    std::vector<vke::SlotContent> m_listed;
    std::vector<Copy> m_copies;
    std::array<bool, 3> m_meshes { false, true, false };
    std::array<uint64_t, 3> m_built {};
    size_t m_current = 0;
    size_t m_made = 0;
    uint32_t m_kept = 0;
    uint64_t m_listedAt = 0;
    uint64_t m_listings = 0;
    uint64_t m_sceneFrame = 0;
    uint64_t m_edits = 1;
    uint64_t m_rebuilds = 0;
    uint64_t m_levelChanges = 0;
    bool m_shown = true;
    bool m_picking = false;
    bool m_levelsEnabled = false;
  };

  // Frames until nothing is visited, which is soon
  void settle(Simulation& simulation,
              const bool velocity,
              const std::string& name)
  {
    uint32_t visits = 1;

    for (int i = 0; i < 12 && visits != 0; ++i)
    {
      visits = simulation.frame(velocity);
    }

    check(visits == 0, name + ": a still frame visits no kept slot");
  }

  void checkVisitCounts(const size_t copies,
                        const bool velocity)
  {
    const std::string name = std::to_string(copies) + " copies" + (velocity ? " with velocity" : "");
    Simulation simulation(180, copies);

    check(simulation.frame(velocity) == 180, name + ": the first frame visits every slot");
    settle(simulation, velocity, name);

    simulation.move(simulation.batched(100), 1.0f);

    for (size_t i = 0; i < copies; ++i)
    {
      check(simulation.frame(velocity) == 1, name + ": one moving object is one visit");
    }

    settle(simulation, velocity, name);

    const uint64_t listings = simulation.getListings();

    for (int i = 0; i < 20; ++i)
    {
      simulation.move(simulation.batched(7), static_cast<float>(i + 1));
      check(simulation.frame(velocity) == 1, name + ": and stays one while it moves");
    }

    settle(simulation, velocity, name);
    check(simulation.getListings() == listings, name + ": a moving one rebuilds no list");
    simulation.scroll(simulation.batched(63), 0.25f);

    for (int i = 0; i < 20; ++i)
    {
      check(simulation.frame(velocity) == 1, name + ": a scrolling one is visited every frame");
    }

    check(simulation.getListings() == listings, name + ": nor does a scrolling one");
    simulation.scroll(simulation.batched(63), 0.0f);
    settle(simulation, velocity, name);

    // Frames that render no view between those that do, as with views rendered on request
    for (int i = 0; i < 6; ++i)
    {
      simulation.skipFrame();
      check(simulation.frame(velocity) == 0, name + ": frames without a view cost no visit");
    }

    // Setting what an object has already is no change
    simulation.move(simulation.batched(100), 1.0f);
    check(simulation.frame(velocity) == 0, name + ": an equal value visits nothing");
  }

  // The cases that an object not visited, and so not counted by its history, could get wrong. One scene goes through
  // them all, in the order of run.
  class VelocityCases {
  public:
    explicit VelocityCases(const size_t copies)
      : m_simulation(20, copies)
    {}

    void run()
    {
      startAndStop();
      withoutVelocity();
      withoutViews();
      withoutTheBatch();
      editTheBatch();
      moveBetweenLists();
      visitAll();
      outline();
      throwing();
    }

  private:
    void still(const int frames)
    {
      for (int i = 0; i < frames; ++i)
      {
        static_cast<void>(m_simulation.frame(true));
      }
    }

    void step(const float x)
    {
      m_simulation.move(m_simulation.batched(3), x);
      static_cast<void>(m_simulation.frame(true));
    }

    void startAndStop()
    {
      still(8);
      step(1.0f); // Starts to move after still frames
      step(2.0f);
      still(8); // Stops

      for (int i = 0; i < 12; ++i)
      {
        step(static_cast<float>(i));
        still(i % 3);
      }
    }

    void withoutVelocity()
    {
      still(8);
      static_cast<void>(m_simulation.frame(false));
      still(1);
      step(20.0f);
      still(4);
      static_cast<void>(m_simulation.frame(false));
      m_simulation.move(m_simulation.batched(3), 21.0f);
      still(4);
    }

    // Frames that render no view
    void withoutViews()
    {
      m_simulation.skipFrame();
      step(22.0f);
      still(8);
      m_simulation.skipFrame();
      still(1);
      step(23.0f);
    }

    // The batch is not submitted for a frame, and then again
    void withoutTheBatch()
    {
      still(8);
      m_simulation.showBatch(false);
      still(1);
      m_simulation.showBatch(true);
      step(24.0f);
      still(8);
      m_simulation.showBatch(false);
      m_simulation.move(m_simulation.batched(3), 25.0f);
      still(2);
      m_simulation.showBatch(true);
      still(3);
    }

    // The batch is edited in the frame another of its objects starts to move
    void editTheBatch()
    {
      still(8);
      m_simulation.setPicking(true);
      step(26.0f);
      still(8);
    }

    // An object leaves the batch for a submission of its own and comes back, moving as it does
    void moveBetweenLists()
    {
      for (const size_t index : { 4u, 1u, 6u, 3u })
      {
        still(8);
        m_simulation.moveBetweenLists(index);
        m_simulation.move(m_simulation.batched(3), static_cast<float>(30 + index));
        still(1);
        step(static_cast<float>(40 + index));
      }
    }

    // Visiting all for another reason, after frames that visited none
    void visitAll()
    {
      still(8);
      m_simulation.enableLevels(true);
      step(50.0f);
      still(8);
    }

    // Outlined while it is not visited, while it moves and when it has just left the batch
    void outline()
    {
      m_simulation.outline(3);
      step(51.0f);
      m_simulation.outline(3);
      still(8);
      m_simulation.moveBetweenLists(0);
      m_simulation.move(m_simulation.batched(0), 52.0f);
      static_cast<void>(m_simulation.frame(true));
      m_simulation.outline(0);
      still(4);
    }

    // A write that throws before a slot was visited must not lose what it took
    void throwing()
    {
      m_simulation.move(m_simulation.batched(5), 60.0f);
      m_simulation.frameThatThrows(0);
      still(4);
      m_simulation.scroll(m_simulation.batched(5), 0.5f);
      m_simulation.move(m_simulation.batched(6), 61.0f);
      m_simulation.frameThatThrows(1);
      static_cast<void>(m_simulation.frame(false));
      still(4);
      // Nor what a slot holds now, which the write that threw took without saying so
      m_simulation.changePipeline(5);
      m_simulation.frameThatThrows(6);
      still(4);
    }

    Simulation m_simulation;
  };

  // Frames of random changes, most of which leave few slots to visit
  class RandomFrames {
  public:
    RandomFrames(const size_t copies,
                 const uint32_t seed)
      : m_simulation(150, copies), m_random(seed)
    {}

    // Returns how many slots the frame visited
    uint32_t step()
    {
      changeObjects();

      // Runs of objects stop scrolling, or the scrolls would pile up
      if (pick(20) == 0)
      {
        stopScrolling();
      }

      const uint32_t choice = pick(160);
      changeLists(choice);
      changeFrames(choice);

      if (pick(20) == 0)
      {
        m_simulation.removeDuplicates();
      }

      return m_simulation.frame(m_velocity);
    }

    void outlineSometimes()
    {
      if (pick(16) == 0)
      {
        m_simulation.outline(pick(2) == 0 ? pick(12) : pick(200));
      }
    }

  private:
    [[nodiscard]] uint32_t pick(const uint32_t bound) { return static_cast<uint32_t>(m_random() % bound); }

    void changeObjects()
    {
      for (uint32_t changes = pick(5); changes > 2; --changes)
      {
        Object& object = m_simulation.batched(pick(8) == 0 ? pick(200) : pick(12));

        switch (pick(8))
        {
          case 0:
            object.revision.assign(object.value, static_cast<float>(pick(3)));
            break;
          case 1:
            m_simulation.scroll(object, 0.25f * static_cast<float>(pick(3)));
            break;
          default:
            // From a small set, so that objects also move back, and are set to where they are
            m_simulation.move(object, static_cast<float>(pick(3)));
            break;
        }
      }
    }

    void stopScrolling()
    {
      for (size_t index = 0; index < 12; ++index)
      {
        m_simulation.scroll(m_simulation.batched(index), 0.0f);
      }
    }

    void changeLists(const uint32_t choice)
    {
      switch (choice)
      {
        case 0: m_simulation.editBatch(m_random); break;
        case 1: m_simulation.editOthers(m_random); break;
        case 2: m_simulation.moveBetweenLists(pick(1000)); break;
        case 3: m_simulation.showBatch(pick(3) != 0); break;
        case 7: m_simulation.replace(m_random); break;
        case 12:
        case 13: m_simulation.showBatch(true); break;
        default: break;
      }
    }

    void changeFrames(const uint32_t choice)
    {
      switch (choice)
      {
        case 4: m_simulation.setPicking(pick(2) == 0); break;
        case 5: m_simulation.enableLevels(pick(2) == 0); break;
        case 6: m_simulation.setMeshLevels(pick(3), pick(2) == 0); break;
        case 8: m_velocity = !m_velocity; break;
        case 9: m_simulation.frameThatThrows(pick(3)); break;
        case 10:
        case 11: m_simulation.skipFrame(); break;
        default: break;
      }
    }

    Simulation m_simulation;
    std::mt19937 m_random;
    bool m_velocity = true;
  };

  void checkRandomFrames(const size_t copies,
                         const uint32_t seed)
  {
    RandomFrames frames(copies, seed);
    int partial = 0;

    for (int i = 0; i < 6000; ++i)
    {
      const int failed = g_failures;
      partial += frames.step() < 40 ? 1 : 0;

      if (failed == 0 && g_failures != 0)
      {
        std::cout << "first failure: copies " << copies << ", seed " << seed << ", step " << i << '\n';
      }

      frames.outlineSometimes();
    }

    check(partial > 2000, "most random frames visit few slots, not " + std::to_string(partial));
  }

  // The renderer goes on drawing the old state after a setter that does not
  void checkSettersRaiseTheRevision()
  {
    std::ifstream file(VKE_RENDER_OBJECT);
    const std::string source { std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>() };
    const std::string start = "void RenderObject::set";
    int setters = 0;

    for (size_t at = source.find(start); at != std::string::npos; at = source.find(start, at + 1))
    {
      const std::string body = source.substr(at, source.find("\n  }", at) - at);
      const std::string name = body.substr(0, body.find('('));

      // An overload may call the other one
      const std::string call = "    " + name.substr(name.find("::") + 2) + "(";

      check(body.find("m_revision.assign(") != std::string::npos || body.find(call) != std::string::npos,
            name + " raises the revision");
      ++setters;
    }

    check(setters == 15, "every setter was found");

    std::ifstream declarations(VKE_RENDER_OBJECT_HEADER);
    const std::string header { std::istreambuf_iterator<char>(declarations), std::istreambuf_iterator<char>() };
    check(header.find(" MarkedRevision m_revision;") != std::string::npos, "the revision the setters raise marks");
  }

} // namespace

int main()
{
  checkSettersRaiseTheRevision();
  checkRevision();
  checkWatermarks();
  checkContent();
  checkTaken();
  checkBoxes();
  checkMarks();
  checkMarkedRevision();
  checkGrowingBesideADroppedObject();
  checkHistoryAcrossGrowth();
  checkRestUntil();
  checkLevelScales();

  for (const size_t copies : { 1u, 2u, 3u })
  {
    checkVisitCounts(copies, false);
    checkVisitCounts(copies, true);
    VelocityCases(copies).run();

    for (const uint32_t seed : { 1234u, 99u })
    {
      checkRandomFrames(copies, seed);
    }
  }

  if (g_failures == 0)
  {
    std::cout << "slotChanges: " << g_checks << " checks passed\n";
    return 0;
  }

  std::cout << "slotChanges: " << g_failures << " of " << g_checks << " checks failed\n";
  return 1;
}
