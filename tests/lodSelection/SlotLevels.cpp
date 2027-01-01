// The choice of levels of detail of the object table's slots (SlotLevels.h), run on real workers over random scenes,
// against the same frames worked out one object at a time, which is the reference.
#include "source/components/renderingManager/renderer3D/SlotLevels.h"
#include "source/utilities/JobPool.h"
#include <glm/gtc/matrix_transform.hpp>
#include <array>
#include <atomic>
#include <cmath>
#include <limits>
#include <random>
#include <string>
#include <thread>
#include <vector>

namespace {

  constexpr uint32_t s_models = 3;
  constexpr uint32_t s_objects = 600;
  constexpr uint32_t s_outlines = 40;

  struct Mesh {
    std::array<float, 4> errors {};
    std::array<float, 4> errorsSquared {};
    uint32_t finestResident = 0;

    [[nodiscard]] std::span<const float> getLodErrorsSquared() const { return errorsSquared; }
    [[nodiscard]] float getLodError(const uint32_t level) const { return level == 0 ? 0.0f : errors[level - 1]; }
    [[nodiscard]] uint32_t getFinestResidentLevel() const { return finestResident; }
  };

  struct Slot {
    uint32_t object = 0;
    uint32_t model = 0; // Its object's
    vke::AABB bounds;
    vke::ViewMask viewMask;
    float scaleSquared = 1.0f;
    bool outline = false;
    bool displaced = false;
    bool hasLevels = true;
    bool seen = false;
  };

  struct Frame {
    std::vector<vke::LodCamera> cameras;
    std::vector<vke::ViewMask> masks;
    std::vector<Slot> slots; // The submissions, then the outlines
    uint32_t submissions = 0;
    uint64_t number = 0;
    uint32_t finestLevel = 0;
    bool duplicates = false;
  };

  struct Result {
    std::vector<uint32_t> levels;
    std::vector<uint32_t> selected;
    std::vector<uint32_t> errorBits;
    uint32_t coarser = 0;
    bool sharedOnWorker = false;
    std::array<vke::GeometryDemand, s_models> demand;
    vke::DemandAlerts alerts;

    explicit Result(const size_t slots)
      : levels(slots, 0), selected(slots, 0), errorBits(slots, 0)
    {
      alerts.reserve(s_models);

      for (uint32_t model = 0; model < s_models; ++model)
      {
        demand[model].alertBelow = 2;
        demand[model].alertIndex = model;
        demand[model].alerts = &alerts;
      }
    }
  };

  class Random {
  public:
    float between(const float low, const float high)
    {
      return std::uniform_real_distribution<float>(low, high)(m_engine);
    }

    uint32_t below(const uint32_t count)
    {
      return std::uniform_int_distribution<uint32_t>(0, count - 1)(m_engine);
    }

    bool oneIn(const uint32_t count) { return below(count) == 0; }

    // A number, now and then one that is not finite
    float maybeBroken(const float value)
    {
      if (oneIn(97))
      {
        return oneIn(2) ? std::numeric_limits<float>::infinity() : std::numeric_limits<float>::quiet_NaN();
      }

      return value;
    }

  private:
    std::mt19937 m_engine { 35 };
  };

  class Scene {
  public:
    Scene()
    {
      for (uint32_t model = 0; model < s_models; ++model)
      {
        for (uint32_t level = 0; level < 4; ++level)
        {
          const float error = 0.01f * static_cast<float>((model + 1) << level);
          m_meshes[model].errors[level] = error;
          m_meshes[model].errorsSquared[level] = error * error;
        }
      }

      for (uint32_t i = 0; i < s_objects; ++i)
      {
        m_positions.push_back({ m_random.between(-40.0f, 40.0f), 0.0f, m_random.between(-40.0f, 40.0f) });
      }
    }

    [[nodiscard]] const Mesh& getMesh(const uint32_t model) const { return m_meshes[model]; }

    Frame next(const uint64_t number, const bool duplicates)
    {
      Frame frame;
      frame.number = number;
      frame.duplicates = duplicates;
      frame.finestLevel = m_random.oneIn(5) ? m_random.below(3) : 0;

      for (Mesh& mesh : m_meshes)
      {
        mesh.finestResident = m_random.oneIn(6) ? m_random.below(3) : 0;
      }

      addViews(frame);

      for (uint32_t object = 0; object < s_objects; ++object)
      {
        m_positions[object] += glm::vec3(m_random.between(-0.4f, 0.4f), 0.0f, m_random.between(-0.4f, 0.4f));

        // Left out now and then, so that its level does not carry over
        if (!m_random.oneIn(9))
        {
          frame.slots.push_back(slotOf(object));
        }
      }

      for (uint32_t i = 0; duplicates && i < s_objects / 4; ++i)
      {
        const Slot& first = frame.slots[m_random.below(static_cast<uint32_t>(frame.slots.size()))];
        Slot again = slotOf(first.object);
        again.scaleSquared = first.scaleSquared; // The one object's
        again.bounds = first.bounds;
        frame.slots.push_back(again);
      }

      frame.submissions = static_cast<uint32_t>(frame.slots.size());

      addOutlines(frame);

      return frame;
    }

  private:
    // Of submitted objects and of others. A box of their own, unlike the renderer's, so that an outline's allow can be the
    // smallest of its object's and shows when it comes too late.
    void addOutlines(Frame& frame)
    {
      for (uint32_t i = 0; i < s_outlines; ++i)
      {
        Slot outline = slotOf(m_random.below(s_objects));

        for (uint32_t slot = 0; slot < frame.submissions; ++slot)
        {
          if (frame.slots[slot].object == outline.object)
          {
            outline.scaleSquared = frame.slots[slot].scaleSquared; // The first choice scales
          }
        }

        outline.outline = true;
        outline.displaced = false;
        outline.hasLevels = true;
        frame.slots.push_back(outline);
      }
    }

    void addViews(Frame& frame)
    {
      const uint32_t count = 1 + m_random.below(3);

      for (uint32_t view = 0; view < count; ++view)
      {
        const glm::mat4 projection = glm::perspective(1.2f, 1.5f, 0.1f, 500.0f);
        const float height = m_random.oneIn(40) ? 0.0f : 900.0f;

        frame.cameras.push_back(vke::makeLodCamera(
          { m_random.between(-30.0f, 30.0f), 2.0f, m_random.between(-30.0f, 30.0f) }, projection, height, 1.0f));
        frame.masks.push_back(vke::ViewMask::fromSlot(view));
      }
    }

    Slot slotOf(const uint32_t object)
    {
      const glm::vec3 position = m_positions[object];
      const float half = m_random.between(0.2f, 1.0f);

      Slot slot;
      slot.object = object;
      slot.model = object % s_models;
      slot.bounds = { .min = position - half, .max = position + half };
      slot.bounds.min.x = m_random.maybeBroken(slot.bounds.min.x);
      slot.viewMask = m_random.oneIn(3) ? vke::ViewMask::fromBits(m_random.below(8)) : vke::ViewMask::all();
      slot.scaleSquared = m_random.oneIn(50) ? 0.0f : m_random.maybeBroken(m_random.between(0.2f, 4.0f));
      slot.displaced = m_random.oneIn(11);
      // Whole objects have levels or none: all of a model's do
      slot.hasLevels = object % 13 != 0;
      slot.seen = m_random.oneIn(2);

      return slot;
    }

    Random m_random;
    std::array<Mesh, s_models> m_meshes;
    std::vector<glm::vec3> m_positions;
  };

  // One object at a time: every allow, then every choice in slot order
  Result serial(const Scene& scene, const Frame& frame, std::vector<vke::LodState>& states)
  {
    Result result(frame.slots.size());

    for (const Slot& slot : frame.slots)
    {
      if (!slot.hasLevels)
      {
        continue;
      }

      if (slot.displaced)
      {
        states[slot.object].requireWhole(frame.number);
        continue;
      }

      states[slot.object].allow(vke::allowedLodErrorSquared(frame.cameras, slot.bounds, !slot.outline,
        [&](const size_t view) { return slot.viewMask.includes(frame.masks[view]); }), frame.number);
    }

    for (size_t i = 0; i < frame.slots.size(); ++i)
    {
      const Slot& slot = frame.slots[i];

      if (!slot.hasLevels)
      {
        continue;
      }

      const Mesh& mesh = scene.getMesh(slot.model);
      const uint32_t selected = states[slot.object].select(mesh.errorsSquared, slot.scaleSquared, frame.finestLevel);
      const uint32_t level = std::max(selected, mesh.finestResident);

      result.selected[i] = selected;
      result.levels[i] = level;

      if (level > mesh.finestResident)
      {
        const float error = mesh.getLodError(level) + mesh.getLodError(mesh.finestResident);
        result.errorBits[i] = vke::objectLodErrorBits(error * std::sqrt(slot.scaleSquared));
      }

      result.coarser += level > selected && !slot.outline ? 1u : 0u;
      result.demand[slot.model].note(selected, slot.seen);
    }

    return result;
  }

  // What the renderer gives chooseSlotLevels, over plain arrays
  struct Pass {
    const Scene& scene;
    const Frame& frame;
    std::vector<vke::LodState>& states;
    Result& result;
    std::atomic<bool>& sharedOnWorker;
    vke::LevelViews views;
    std::thread::id caller = std::this_thread::get_id();

    // What several slots share is for the calling thread alone
    void noteThread(const uint32_t slot) const
    {
      if ((frame.duplicates || frame.slots[slot].outline) && std::this_thread::get_id() != caller)
      {
        sharedOnWorker = true;
      }
    }

    [[nodiscard]] bool hasLevels(const uint32_t slot) const { return frame.slots[slot].hasLevels; }

    void allow(const uint32_t slot) const
    {
      noteThread(slot);

      const Slot& input = frame.slots[slot];

      vke::allowSlotLevel(states[input.object], views, input.bounds, input.viewMask, !input.outline, input.displaced);
    }

    bool choose(const uint32_t slot) const
    {
      noteThread(slot);

      const Slot& input = frame.slots[slot];
      const vke::SlotLevel chosen = vke::chooseSlotLevel(states[input.object], scene.getMesh(input.model),
                                                         input.scaleSquared, frame.finestLevel);

      result.selected[slot] = chosen.selected;
      result.levels[slot] = chosen.level;
      result.errorBits[slot] = chosen.errorBits;

      return chosen.level > chosen.selected;
    }

    [[nodiscard]] uint32_t getOutlineCount() const
    {
      return static_cast<uint32_t>(frame.slots.size()) - frame.submissions;
    }

    void allowOutline(const uint32_t index) const { allow(frame.submissions + index); }

    void chooseOutline(const uint32_t index) const { static_cast<void>(choose(frame.submissions + index)); }
  };

  Result parallel(const Scene& scene,
                  const Frame& frame,
                  std::vector<vke::LodState>& states,
                  vke::JobPool& pool)
  {
    Result result(frame.slots.size());
    std::atomic<bool> sharedOnWorker { false };
    Pass pass { scene, frame, states, result, sharedOnWorker, { frame.cameras, frame.masks, frame.number } };

    result.coarser = vke::chooseSlotLevels(pass, &pool, frame.submissions, 7, frame.duplicates);
    result.sharedOnWorker = sharedOnWorker;

    vke::foldLevelDemands(frame.submissions,
      [&](const uint32_t slot) {
        const Slot& input = frame.slots[slot];

        return input.hasLevels
          ? vke::LevelDemand { &scene.getMesh(input.model), result.selected[slot], input.seen }
          : vke::LevelDemand {};
      },
      [&](const uint32_t slot, const uint32_t level, const bool seen) {
        result.demand[frame.slots[slot].model].note(level, seen);
      });

    for (size_t i = frame.submissions; i < frame.slots.size(); ++i)
    {
      result.demand[frame.slots[i].model].note(result.selected[i], frame.slots[i].seen);
    }

    return result;
  }

  bool sameDemand(const Result& a, const Result& b)
  {
    bool same = std::ranges::equal(a.alerts.first(s_models), b.alerts.first(s_models));

    for (uint32_t model = 0; model < s_models; ++model)
    {
      same = same && a.demand[model].finestLevel == b.demand[model].finestLevel &&
             a.demand[model].seen == b.demand[model].seen;
    }

    return same;
  }

  // Runs of one model in slot order, so that the demand fold has runs longer than one and gaps in them
  void checkFold(void (*check)(bool, const std::string&))
  {
    const std::array<int, 2> models {};
    const std::array<vke::LevelDemand, 7> demands { {
      {}, { &models[0], 3, false }, { &models[0], 1, false }, {}, { &models[0], 2, true }, { &models[1], 2, false }, {}
    } };

    std::string noted;

    vke::foldLevelDemands(static_cast<uint32_t>(demands.size()),
      [&](const uint32_t slot) { return demands[slot]; },
      [&](const uint32_t slot, const uint32_t level, const bool seen) {
        noted += std::to_string(slot) + ':' + std::to_string(level) + (seen ? "s " : " ");
      });

    check(noted == "1:1s 5:2 ", "a run of one model is noted once, with its finest level and whether one was seen");
  }

} // namespace

void checkSlotLevels(void (*check)(bool, const std::string&))
{
  checkFold(check);

  vke::JobPool pool(4);

  for (const bool duplicates : { false, true })
  {
    Scene scene;
    std::vector<vke::LodState> expectedStates(s_objects);
    std::vector<vke::LodState> states(s_objects);

    bool levels = true;
    bool errors = true;
    bool demand = true;
    bool counts = true;
    bool onCaller = true;
    uint32_t coarser = 0;
    uint64_t number = 0;

    for (int i = 0; i < 300; ++i)
    {
      number += i % 50 == 49 ? 2 : 1;

      const Frame frame = scene.next(number, duplicates);
      const Result expected = serial(scene, frame, expectedStates);
      const Result result = parallel(scene, frame, states, pool);

      levels = levels && result.levels == expected.levels && result.selected == expected.selected;
      errors = errors && result.errorBits == expected.errorBits;
      demand = demand && sameDemand(result, expected);
      counts = counts && result.coarser == expected.coarser;
      coarser += expected.coarser;
      onCaller = onCaller && !result.sharedOnWorker;
    }

    const std::string with = duplicates ? " with duplicates" : "";

    check(levels, "every slot's level is the serial one" + with);
    check(errors, "and its error bits" + with);
    check(demand, "and what the models are asked for" + with);
    check(counts && coarser > 0, "and the number of coarser objects" + with);
    check(onCaller, "and no worker touches an object behind several slots" + with);
  }
}
