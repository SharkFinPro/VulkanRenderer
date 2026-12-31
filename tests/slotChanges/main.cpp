// Headless checks of what lets the renderer skip unchanged objects: utilities/Revision.h and renderer3D/SlotChanges.h,
// the latter also against a table that computes everything every frame, and that every setter of RenderObject raises its
// revision. No engine, no GPU: ctest runs this.
#include "components/renderingManager/renderer3D/SlotChanges.h"
#include "utilities/Revision.h"
#include <glm/gtc/matrix_transform.hpp>
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <fstream>
#include <iostream>
#include <iterator>
#include <limits>
#include <memory>
#include <random>
#include <string>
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
  }

  struct Object {
    vke::Revision revision;
    glm::mat4 model { 1.0f };
    float value = 0.0f;
    vke::TransformHistory history;
    vke::TransformHistory control; // Advanced at every submission, as if nothing were skipped
  };

  struct Entry {
    glm::mat4 model { -1.0f };
    float value = -1.0f;
    uint32_t pickId = 0;

    bool operator==(const Entry&) const = default;
  };

  struct Submission {
    std::shared_ptr<Object> object;
    uint32_t pickId = 0;
  };

  struct Copy {
    std::vector<Entry> entries;
    std::vector<glm::mat4> previous;
    uint64_t entriesWrittenAt = 0;
    uint64_t previousWrittenAt = 0;
  };

  constexpr size_t s_capacity = 24;

  // What Renderer3D does with its slots, on toy objects, beside a control that recomputes everything
  class Simulation {
  public:
    Simulation()
    {
      for (Copy& copy : m_copies)
      {
        replace(copy);
      }

      for (int i = 0; i < 8; ++i)
      {
        m_list.push_back({ std::make_shared<Object>(), 0 });
      }
    }

    // Returns the number of slots computed again. A retry is the same frame once more, as after a render that threw.
    uint32_t frame(const bool velocity,
                   const bool retry = false)
    {
      if (!retry)
      {
        ++m_sceneFrame;
        m_current = (m_current + 1) % m_copies.size();
      }

      Copy& copy = m_copies[m_current];
      const auto count = static_cast<uint32_t>(m_list.size());

      if (!velocity)
      {
        releasePrevious();
      }

      m_changes.beginFrame(count);
      m_cache.resize(count);
      uint32_t computed = 0;

      for (uint32_t slot = 0; slot < count; ++slot)
      {
        computed += write(slot, copy, velocity) ? 1 : 0;
      }

      if (computed > 0)
      {
        m_changes.noteChange();
      }

      copy.entriesWrittenAt = m_changes.getFrame();
      copy.previousWrittenAt = velocity ? m_changes.getFrame() : 0;

      // Other entries follow the submissions' in the table
      std::fill(copy.entries.begin() + count, copy.entries.end(), Entry {});
      std::fill(copy.previous.begin() + count, copy.previous.end(), glm::mat4(-1.0f));

      list();
      compare(copy, velocity);

      return computed;
    }

    void skipFrame() { ++m_sceneFrame; }

    void mutate(std::mt19937& random)
    {
      const auto pick = [&random](const size_t bound) { return static_cast<size_t>(random() % bound); };
      const size_t slot = pick(m_list.size());

      switch (pick(10))
      {
        case 0:
        case 1:
          // From a small set, so that objects also move back, and are set to where they are
          move(slot, static_cast<float>(pick(3)));
          break;
        case 2:
          m_list[slot].object->revision.assign(m_list[slot].object->value, static_cast<float>(pick(3)));
          break;
        case 3:
          m_list[slot].pickId = static_cast<uint32_t>(pick(3));
          break;
        case 4:
          add(slot);
          break;
        case 5:
          remove(slot);
          break;
        case 6:
          std::swap(m_list[slot], m_list[pick(m_list.size())]);
          break;
        case 7:
          // A duplicate
          m_list[slot].object = m_list[pick(m_list.size())].object;
          break;
        case 8:
          // Deleted, and another in its place, maybe at its address
          m_list[slot].object.reset();
          m_list[slot].object = std::make_shared<Object>();
          break;
        default:
          replace(m_copies[pick(m_copies.size())]);
          break;
      }
    }

    void move(const size_t slot,
              const float x)
    {
      Object& object = *m_list[slot].object;
      object.revision.assign(object.model, glm::translate(glm::mat4(1.0f), glm::vec3(x, 0.0f, 0.0f)));
    }

  private:
    static void replace(Copy& copy)
    {
      copy.entries.assign(s_capacity, Entry {});
      copy.previous.assign(s_capacity, glm::mat4(-1.0f));
      copy.entriesWrittenAt = 0;
      copy.previousWrittenAt = 0;
    }

    void releasePrevious()
    {
      for (Copy& copy : m_copies)
      {
        std::ranges::fill(copy.previous, glm::mat4(-1.0f));
        copy.previousWrittenAt = 0;
      }
    }

    void add(const size_t slot)
    {
      if (m_list.size() < s_capacity)
      {
        m_list.insert(m_list.begin() + static_cast<std::ptrdiff_t>(slot), { std::make_shared<Object>(), 0 });
      }
    }

    void remove(const size_t slot)
    {
      if (m_list.size() > 1)
      {
        m_list.erase(m_list.begin() + static_cast<std::ptrdiff_t>(slot));
      }
    }

    bool write(const uint32_t slot,
               Copy& copy,
               const bool velocity)
    {
      const auto& [object, pickId] = m_list[slot];
      const bool changed = m_changes.update(slot, { .revision = object->revision.get(), .pickId = pickId }, false);

      if (changed)
      {
        m_cache[slot] = { object->model, object->value, pickId };
      }

      if (m_changes.isBehind(slot, copy.entriesWrittenAt))
      {
        copy.entries[slot] = m_cache[slot];
      }

      if (velocity)
      {
        m_changes.writePreviousModel(slot, changed, object->history, object->model, m_sceneFrame,
                                     copy.previousWrittenAt, copy.previous[slot]);
      }

      return changed;
    }

    // A list kept until something changes, as the renderer keeps its sorted candidates
    void list()
    {
      if (!m_changes.changedSince(m_listedAt))
      {
        return;
      }

      m_listed.clear();

      for (const Submission& submission : m_list)
      {
        m_listed.push_back(submission.object->revision.get());
      }

      m_listedAt = m_changes.getFrame();
    }

    void compare(const Copy& copy,
                 const bool velocity)
    {
      const std::string at = " in frame " + std::to_string(m_sceneFrame);

      check(m_listed.size() == m_list.size(), "the kept list's length" + at);

      for (size_t slot = 0; slot < m_list.size(); ++slot)
      {
        const auto& [object, pickId] = m_list[slot];

        check(copy.entries[slot] == Entry { object->model, object->value, pickId }, "an entry" + at);
        check(slot >= m_listed.size() || m_listed[slot] == object->revision.get(), "the kept list" + at);

        if (velocity)
        {
          check(copy.previous[slot] == object->control.advance(object->model, m_sceneFrame), "a previous model" + at);
        }
      }
    }

    vke::SlotChanges m_changes;
    std::vector<Submission> m_list;
    std::vector<Entry> m_cache;
    std::vector<uint64_t> m_listed;
    std::array<Copy, 2> m_copies;
    size_t m_current = 0;
    uint64_t m_listedAt = 0;
    uint64_t m_sceneFrame = 0;
  };

  void checkSimulation()
  {
    Simulation simulation;
    std::mt19937 random(1234u);

    static_cast<void>(simulation.frame(true));

    for (int i = 0; i < 20000; ++i)
    {
      // Often none, so that objects come to rest
      for (uint32_t mutations = random() % 6; mutations > 3; --mutations)
      {
        simulation.mutate(random);
      }

      if (random() % 16 == 0)
      {
        simulation.skipFrame();
      }

      // In runs, so that there are frames with and without velocity in a row
      const bool velocity = (i / 37) % 4 != 3;
      static_cast<void>(simulation.frame(velocity));

      if (random() % 16 == 0)
      {
        simulation.mutate(random);
        static_cast<void>(simulation.frame(velocity, true));
      }
    }

    static_cast<void>(simulation.frame(true));
    check(simulation.frame(true) == 0, "a still frame computes nothing");
    simulation.move(0, 100.0f);
    check(simulation.frame(true) != 0, "a move is computed");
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

    check(setters == 14, "every setter was found");
  }

} // namespace

int main()
{
  checkSettersRaiseTheRevision();
  checkRevision();
  checkWatermarks();
  checkSimulation();

  if (g_failures == 0)
  {
    std::cout << "slotChanges: " << g_checks << " checks passed\n";
    return 0;
  }

  std::cout << "slotChanges: " << g_failures << " of " << g_checks << " checks failed\n";
  return 1;
}
