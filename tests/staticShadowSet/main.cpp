// Headless checks of which casters the static shadow BLAS holds: settling, debounce, leaving and lifetimes. No engine, no
// GPU: ctest runs this.
#include "source/components/renderingManager/renderer3D/StaticShadowSet.h"
#include "ReferenceShadowSet.h"
#include <glm/mat4x4.hpp>
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <memory>
#include <random>
#include <utility>
#include <vector>

namespace {

  using vke::StaticShadowSet;

  constexpr uint64_t s_settle = StaticShadowSet::s_settleFrames;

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

  // Stands for a render object: its address and lifetime. The model is any distinct address.
  struct Object {
    std::shared_ptr<int> alive = std::make_shared<int>(0);
    const void* address = alive.get();
    int models[2] = {};
    int model = 0;
    glm::mat4 matrix{1.0f};
    uint32_t triangles = 12;
    bool casts = true;
    bool cutout = false;
    bool everyLight = true;
    bool apart = false;

    [[nodiscard]] StaticShadowSet::Caster caster() const
    {
      return { address, alive, &models[model], matrix, triangles, casts, cutout, everyLight, apart };
    }
  };

  bool update(StaticShadowSet& set,
              const std::vector<const Object*>& objects)
  {
    std::vector<StaticShadowSet::Caster> casters;

    for (const Object* object : objects)
    {
      casters.push_back(object->caster());
    }

    return set.update(casters);
  }

  // Updates count times and returns how many of them asked for a rebuild
  int run(StaticShadowSet& set,
          const std::vector<const Object*>& objects,
          const uint64_t count)
  {
    int rebuilds = 0;

    for (uint64_t i = 0; i < count; ++i)
    {
      rebuilds += update(set, objects) ? 1 : 0;
    }

    return rebuilds;
  }

  // Long enough for anything eligible to have joined
  void settle(StaticShadowSet& set,
              const std::vector<const Object*>& objects)
  {
    run(set, objects, 3 * s_settle);
  }

  // A call, so that static analysis does not read the two writes as one overwriting the other
  void setCasting(Object& object,
                  const bool casts)
  {
    object.casts = casts;
  }

  void setCutout(Object& object,
                 const bool cutout)
  {
    object.cutout = cutout;
  }

  void checkSettling()
  {
    StaticShadowSet set;
    const Object a;
    const Object b;
    const std::vector<const Object*> objects{ &a, &b };

    // First seen in frame 1, so settled in frame 1 + s_settle
    check(run(set, objects, s_settle) == 0, "nothing is merged before the settle time");
    check(!set.isMerged(0) && !set.isMerged(1), "no caster is merged before the settle time");
    check(update(set, objects), "settled casters ask for a rebuild");
    check(set.isMerged(0) && set.isMerged(1), "settled casters are merged");
    check(run(set, objects, 3 * s_settle) == 0, "a still set is not rebuilt");
    check(set.isMerged(0) && set.isMerged(1), "a still set stays merged");
  }

  void checkDebounce()
  {
    StaticShadowSet set;
    const Object a;
    const Object b;
    const Object c;

    run(set, { &a }, 10);
    // b settles 10 frames after a, inside the gap after a's rebuild
    run(set, { &a, &b }, s_settle - 10);
    check(update(set, { &a, &b }), "the first caster joins when it has settled");
    check(set.isMerged(0) && !set.isMerged(1), "a caster seen later has not settled yet");
    check(run(set, { &a, &b }, s_settle - 1) == 0, "additions wait out the gap between rebuilds");
    check(update(set, { &a, &b }), "the addition happens after the gap");
    check(set.isMerged(1), "the later caster joined");

    // A removal does not wait
    check(update(set, { &a, &b, &c }) == false, "a new caster alone rebuilds nothing");
    check(update(set, { &a, &c }), "a removal right after a rebuild is not debounced");
  }

  void checkBurst()
  {
    StaticShadowSet set;
    Object first;
    Object second;
    Object third;
    const Object still;
    const std::vector<const Object*> objects{ &first, &second, &third, &still };

    settle(set, objects);

    // Positive control: long after a rebuild, only the departed caster leaves
    first.matrix[3][0] = 1.0f;
    check(update(set, objects), "an isolated departure rebuilds at once");
    check(!set.isMerged(0) && set.isMerged(1) && set.isMerged(2) && set.isMerged(3),
          "an isolated departure keeps the others merged");

    second.matrix[3][0] = 1.0f;
    check(update(set, objects), "a departure right after a rebuild changes the set at once");
    check(!set.isMerged(1) && !set.isMerged(2) && !set.isMerged(3), "it takes every caster with it");

    third.matrix[3][0] = 1.0f;
    check(!update(set, objects), "further departures in the burst rebuild nothing");
    check(run(set, objects, s_settle - 2) == 0, "nothing merges again before the gap has passed");
    check(!set.isMerged(3), "the still caster is its own instance through the gap");
    check(update(set, objects), "the still casters merge again after the gap");
    check(set.isMerged(3) && !set.isMerged(0) && !set.isMerged(1), "the departed casters stay out");
    check(!set.isMerged(2), "a caster moved during the gap has yet to settle");
    run(set, objects, 2 * s_settle);
    check(set.isMerged(2), "a caster moved while unmerged joins once it has settled");
  }

  void checkLeaving()
  {
    StaticShadowSet set;
    Object moved;
    Object remodelled;
    Object uncast;
    const Object removed;
    const Object still;
    std::vector<const Object*> objects{ &moved, &remodelled, &uncast, &removed, &still };

    settle(set, objects);
    check(set.isMerged(0) && set.isMerged(1) && set.isMerged(2) && set.isMerged(3) && set.isMerged(4),
          "all casters are merged at the start");

    moved.matrix[3][0] = 2.0f;
    check(update(set, objects), "a moved caster rebuilds at once");
    check(!set.isMerged(0) && set.isMerged(4), "only the moved caster left");

    run(set, objects, s_settle);
    remodelled.model = 1;
    check(update(set, objects), "a changed model rebuilds at once");
    check(!set.isMerged(1) && set.isMerged(4), "the remodelled caster left");

    run(set, objects, s_settle);
    setCasting(uncast, false);
    check(update(set, objects), "a caster that stops casting rebuilds at once");
    check(!set.isMerged(2) && set.isMerged(4), "the non-casting object left");

    run(set, objects, s_settle);
    objects.erase(objects.begin() + 3);
    check(update(set, objects), "a removed caster rebuilds at once");
    check(set.isMerged(3), "the caster after the removed one is still merged");

    setCasting(uncast, true);
    check(run(set, objects, 3 * s_settle) == 0, "restless casters ask for no rebuild");
    check(!set.isMerged(0) && !set.isMerged(1) && !set.isMerged(2), "restless casters never join again");
    check(set.isMerged(3), "the still caster stays merged");
  }

  // Casters are found again wherever a frame puts them, though the order of the frame before is tried first
  void checkReordered()
  {
    StaticShadowSet set;
    const Object a;
    Object uncast;
    uncast.casts = false;
    Object c;
    c.matrix[3][0] = 5.0f;

    settle(set, { &a, &uncast, &c });
    check(set.isMerged(0) && !set.isMerged(1) && set.isMerged(2), "merged before reordering");

    check(!update(set, { &uncast, &c, &a }), "reordering the casters rebuilds nothing");
    check(!set.isMerged(0) && set.isMerged(1) && set.isMerged(2), "each caster keeps its state when reordered");

    check(!update(set, { &c, &a, &uncast }), "reordering again rebuilds nothing");
    check(set.isMerged(0) && set.isMerged(1) && !set.isMerged(2), "the states follow the objects");

    c.matrix[3][0] = 6.0f;
    check(update(set, { &a, &c, &uncast }), "a caster that moves as it changes place rebuilds at once");
    check(set.isMerged(0) && !set.isMerged(1) && !set.isMerged(2), "only the moved one left");
  }

  void checkReturningInAnotherOrder()
  {
    StaticShadowSet set;
    const Object a;
    const Object b;
    Object uncast;
    uncast.casts = false;

    settle(set, { &a, &b, &uncast });
    check(update(set, { &a, &uncast }), "a merged caster that leaves the list rebuilds at once");
    check(set.isMerged(0) && !set.isMerged(1), "the casters that stay keep their state");

    check(!update(set, { &uncast, &b, &a }), "its return in another order rebuilds nothing");
    check(!set.isMerged(0) && !set.isMerged(1) && set.isMerged(2),
          "the returned caster is restless, the others are not");

    run(set, { &b, &a, &uncast }, 3 * s_settle);
    check(!set.isMerged(0) && set.isMerged(1) && !set.isMerged(2), "and stays so");
  }

  void checkHidden()
  {
    StaticShadowSet set;
    const Object merged;
    const Object young;
    const Object still;

    settle(set, { &merged, &still });
    check(set.isMerged(0), "merged before hiding");
    check(update(set, { &still }), "hiding a merged caster rebuilds at once");
    check(run(set, { &still }, s_settle) == 0, "a hidden caster asks for nothing more");
    run(set, { &still, &merged }, 3 * s_settle);
    check(!set.isMerged(1) && set.isMerged(0), "a blinking caster stays out");

    // Hidden before it was merged: it settles again from when it returns
    run(set, { &still, &young }, 10);
    run(set, { &still }, s_settle);
    check(run(set, { &still, &young }, s_settle - 1) == 0, "time spent hidden does not count as holding still");
    check(update(set, { &still, &young }) && set.isMerged(1), "an object hidden while unmerged can still join");
  }

  void checkReusedAddress()
  {
    StaticShadowSet set;
    Object first;
    const void* address = first.address;

    settle(set, { &first });
    check(set.isMerged(0), "merged before it is destroyed");

    first.alive.reset();

    // Same address, model and matrix: only the lifetime tells them apart
    Object second;
    second.address = address;

    StaticShadowSet::Caster reused = second.caster();
    reused.model = &first.models[0];

    check(set.update(std::vector{ reused }), "a new object at the address rebuilds at once");
    check(!set.isMerged(0), "the new object is not merged yet");

    int rebuilds = 0;

    for (uint64_t i = 0; i < s_settle; ++i)
    {
      rebuilds += set.update(std::vector{ reused }) ? 1 : 0;
    }

    check(rebuilds == 1 && set.isMerged(0), "the new object is not restless and joins in its turn");
  }

  void checkDestroyed()
  {
    StaticShadowSet set;
    Object gone;
    const Object still;

    settle(set, { &gone, &still });
    gone.alive.reset();
    check(update(set, { &still }), "a destroyed caster rebuilds at once");
    check(set.isMerged(0), "the other caster stays");
    check(run(set, { &still }, 3 * s_settle) == 0, "nothing more once it is gone");
  }

  void checkIneligible()
  {
    StaticShadowSet set;
    Object infinite;
    infinite.matrix[3][1] = std::numeric_limits<float>::infinity();
    Object flat;
    flat.matrix[1][1] = 0.0f;
    Object mirrored;
    mirrored.matrix[0][0] = -1.0f;
    Object empty;
    empty.triangles = 0;
    Object uncast;
    uncast.casts = false;
    const std::vector<const Object*> objects{ &infinite, &flat, &mirrored, &empty, &uncast };

    check(run(set, objects, 3 * s_settle) == 1, "only one rebuild for the one caster that can be merged");
    check(!set.isMerged(0), "an infinite matrix is not merged");
    check(!set.isMerged(1), "a flattened object is not merged");
    check(set.isMerged(2), "a mirrored object is merged");
    check(!set.isMerged(3), "an object without triangles is not merged");
    check(!set.isMerged(4), "an object that casts no shadow is not merged");
  }

  // A cut-out caster is never merged; turning a merged one cut out takes it out at once, and back again it may rejoin
  void checkAlphaCutout()
  {
    StaticShadowSet set;
    Object fence;
    fence.cutout = true;
    Object wall;
    const std::vector<const Object*> objects{ &fence, &wall };

    settle(set, objects);
    check(!set.isMerged(0) && set.isMerged(1), "a cut-out caster is not merged");

    setCutout(wall, true);
    check(update(set, objects), "a merged caster turned cut out leaves at once");
    check(!set.isMerged(1), "it is its own instance again");

    setCutout(wall, false);
    setCutout(fence, false);
    settle(set, objects);
    check(set.isMerged(0) && set.isMerged(1), "opaque again and still, both casters are merged");
  }

  void setTriangles(Object& object,
                    const uint32_t triangles)
  {
    object.triangles = triangles;
  }

  // A model that loses or gains levels of detail has another acceleration structure
  void checkOtherLevel()
  {
    StaticShadowSet set;
    Object a;
    const Object b;
    const std::vector<const Object*> objects{ &a, &b };

    settle(set, objects);

    setTriangles(a, 6);
    check(update(set, objects), "a merged caster with other triangles leaves at once");
    check(!set.isMerged(0) && !set.isMerged(1), "and all with it, so that nothing is built");
    check(run(set, objects, 100) == 0, "nor later while others may follow");

    setTriangles(a, 3);
    check(run(set, objects, StaticShadowSet::s_streamedSettleFrames) == 0, "each of which starts the wait again");
    check(update(set, objects), "then they are merged at once");
    check(set.isMerged(0) && set.isMerged(1), "all of them");
  }

  // What a merged caster brings is counted anew when its triangles change, down to none
  void checkEmptiedMember()
  {
    StaticShadowSet set;
    Object a;

    settle(set, { &a });
    setTriangles(a, 0);
    check(!update(set, { &a }), "a merged caster left without triangles leaves nothing merged to take apart");
  }

  void checkBudget()
  {
    StaticShadowSet set;
    Object large;
    large.triangles = static_cast<uint32_t>(StaticShadowSet::s_maxMergedTriangles - 100);
    Object tooLarge;
    tooLarge.triangles = 101;
    Object fitting;
    fitting.triangles = 100;

    settle(set, { &large, &tooLarge, &fitting });
    check(set.isMerged(0) && set.isMerged(2), "casters that fit are merged");
    check(!set.isMerged(1), "a caster past the budget is not merged");
    check(run(set, { &large, &tooLarge, &fitting }, 3 * s_settle) == 0, "a full set is not rebuilt for what does not fit");
    check(update(set, { &tooLarge, &fitting }), "removing a member rebuilds");
    check(set.isMerged(0), "the freed room is used");
  }

  void shadowEveryLight(const std::vector<Object*>& objects, const bool everyLight)
  {
    for (Object* const object : objects)
    {
      object->everyLight = everyLight;
    }
  }

  // A caster that some light is not shadowed by cannot be in the one instance every shadow ray meets
  void checkShadowsEveryLight()
  {
    StaticShadowSet set;
    Object first;
    Object second;
    second.everyLight = false;
    const std::vector<const Object*> objects { &first, &second };

    run(set, objects, StaticShadowSet::s_settleFrames + 1);
    check(set.isMerged(0) && !set.isMerged(1), "only a caster that shadows every light merges");

    shadowEveryLight({ &first }, false);
    check(update(set, objects) && !set.isMerged(0), "a merged caster that stops shadowing every light leaves at once");

    shadowEveryLight({ &first, &second }, true);
    run(set, objects, 2 * StaticShadowSet::s_settleFrames + 1);
    check(set.isMerged(0) && set.isMerged(1), "both merge again once they shadow every light and have settled");
  }

  // A rig's part moves with its pose, so it keeps its own instance even while it holds still
  void checkStaysApart()
  {
    StaticShadowSet set;
    Object part;
    part.apart = true;
    const Object still;
    const std::vector<const Object*> objects { &part, &still };

    settle(set, objects);
    check(!set.isMerged(0), "a caster that stays apart is not merged however long it holds still");
    check(set.isMerged(1), "while another one is");
    check(run(set, objects, 3 * s_settle) == 0, "nor is the set rebuilt for it");
  }

  // Random casters given in full to the reference every frame, and to the set as the ray tracer gives them: all when the
  // list differs from the one it last had, else only the casters that differ
  class Differential {
  public:
    explicit Differential(const uint32_t seed)
      : m_random(seed)
    {
      // Some are large enough that not all fit, and some objects' models never change
      for (Object& object : m_objects)
      {
        object.triangles = chance(0.3) ? static_cast<uint32_t>(StaticShadowSet::s_maxMergedTriangles / 3) : 100;
        m_list.push_back(&object);
      }
    }

    struct Counts {
      uint64_t mismatches = 0;
      uint64_t rebuilds = 0;
      uint64_t changedUpdates = 0;
      uint64_t merged = 0;
      uint64_t returns = 0;
    };

    void run(const uint64_t frames,
             Counts& counts)
    {
      for (uint64_t frame = 0; frame < frames; ++frame)
      {
        // Long calm stretches let casters settle and streaming pass
        if (chance(0.0015))
        {
          m_churn = chance(0.5) ? 0.3 : 0.0;
        }

        if (chance(std::max(m_churn, 0.004)))
        {
          change(counts);
        }

        // The ray tracer replaces its set when merging is turned off or runs out of memory
        if (chance(0.0003))
        {
          m_set = {};
          m_reference = {};
          m_given.clear();
          m_fresh = true;
          continue;
        }

        step(counts);
      }
    }

  private:
    std::mt19937 m_random;
    std::vector<Object> m_objects = std::vector<Object>(10);
    std::vector<Object*> m_list;
    std::vector<Object*> m_hidden;

    StaticShadowSet m_set;
    reference::StaticShadowSet m_reference;
    std::vector<StaticShadowSet::Caster> m_given;
    bool m_fresh = true;
    double m_churn = 0.0;

    bool chance(const double probability)
    {
      return std::uniform_real_distribution<>(0.0, 1.0)(m_random) < probability;
    }

    size_t below(const size_t count)
    {
      return std::uniform_int_distribution<size_t>(0, count - 1)(m_random);
    }

    void changeTriangles(Object& object)
    {
      if (chance(0.3))
      {
        object.triangles = object.triangles > 100 ? object.triangles - 1 : 101;
      }
      else if (chance(0.1))
      {
        object.triangles = 0;
      }
    }

    void changeShadowing(Object& object)
    {
      if (chance(0.5))
      {
        object.everyLight = chance(0.7);
      }
      else
      {
        object.apart = chance(0.3);
      }
    }

    void change(Counts& counts)
    {
      const size_t kind = below(10);

      if (kind == 0 && !m_hidden.empty())
      {
        const size_t i = below(m_hidden.size());
        m_list.insert(m_list.begin() + static_cast<ptrdiff_t>(below(m_list.size() + 1)), m_hidden[i]);
        m_hidden.erase(m_hidden.begin() + static_cast<ptrdiff_t>(i));
        ++counts.returns;
        return;
      }

      if (m_list.empty())
      {
        return;
      }

      const size_t i = below(m_list.size());
      Object& object = *m_list[i];

      switch (kind)
      {
        case 1:
          m_hidden.push_back(&object);
          m_list.erase(m_list.begin() + static_cast<ptrdiff_t>(i));
          break;
        case 2: std::swap(m_list[i], m_list[below(m_list.size())]); break;
        case 3: object.matrix[3][0] += 1.0f; break;
        case 4: object.casts = chance(0.7); break;
        case 5: object.cutout = chance(0.3); break;
        case 6: changeShadowing(object); break;
        case 7: changeTriangles(object); break;
        case 8:
          // Another object at the address
          object.alive = std::shared_ptr<int>(std::make_shared<int>(0));
          break;
        default: object.model = chance(0.2) ? 1 - object.model : object.model; break;
      }
    }

    static bool same(const StaticShadowSet::Caster& a,
                     const StaticShadowSet::Caster& b)
    {
      return a.object == b.object && !a.lifetime.owner_before(b.lifetime) && !b.lifetime.owner_before(a.lifetime) &&
             a.model == b.model && a.matrix == b.matrix && a.triangleCount == b.triangleCount &&
             a.castsShadows == b.castsShadows && a.alphaCutout == b.alphaCutout &&
             a.shadowsEveryLight == b.shadowsEveryLight && a.staysApart == b.staysApart;
    }

    bool updateSet(const std::vector<StaticShadowSet::Caster>& casters,
                   Counts& counts)
    {
      const bool sameList = !m_fresh && std::ranges::equal(casters, m_given, {}, &StaticShadowSet::Caster::object,
                                                           &StaticShadowSet::Caster::object);
      std::vector<StaticShadowSet::ChangedCaster> changed;

      for (uint32_t i = 0; sameList && i < casters.size(); ++i)
      {
        // A scrolling object is given though its caster is as it was
        if (!same(casters[i], m_given[i]) || chance(0.02))
        {
          changed.push_back({ i, casters[i] });
        }
      }

      m_given = casters;
      m_fresh = false;
      counts.changedUpdates += sameList ? 1 : 0;

      return sameList ? m_set.updateChanged(changed) : m_set.update(casters);
    }

    void step(Counts& counts)
    {
      std::vector<StaticShadowSet::Caster> casters;

      for (const Object* object : m_list)
      {
        casters.push_back(object->caster());
      }

      const bool expected = m_reference.update(casters);
      bool matches = updateSet(casters, counts) == expected;

      for (size_t i = 0; i < casters.size(); ++i)
      {
        matches = matches && m_set.isMerged(i) == m_reference.isMerged(i);
        counts.merged += m_reference.isMerged(i) ? 1 : 0;
      }

      counts.rebuilds += expected ? 1 : 0;
      counts.mismatches += matches ? 0 : 1;
    }
  };

  void checkAgainstReference()
  {
    Differential::Counts counts;

    for (uint32_t seed = 1; seed <= 60; ++seed)
    {
      Differential(seed).run(20000, counts);
    }

    std::cout << "differential: " << counts.rebuilds << " rebuilds, " << counts.changedUpdates << " partial updates, "
              << counts.returns << " returns, " << counts.mismatches << " mismatches\n";

    check(counts.mismatches == 0, "the set decides every frame as one given every caster does");
    check(counts.rebuilds > 1000 && counts.changedUpdates > 100000 && counts.returns > 100 && counts.merged > 100000,
          "the random frames merge, rebuild, return and update in part often");
  }

} // namespace

int main()
{
  checkSettling();
  checkDebounce();
  checkBurst();
  checkLeaving();
  checkReordered();
  checkReturningInAnotherOrder();
  checkHidden();
  checkReusedAddress();
  checkDestroyed();
  checkIneligible();
  checkAlphaCutout();
  checkShadowsEveryLight();
  checkStaysApart();
  checkOtherLevel();
  checkEmptiedMember();
  checkBudget();
  checkAgainstReference();

  std::cout << g_checks - g_failures << '/' << g_checks << " checks passed\n";

  return g_failures == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
