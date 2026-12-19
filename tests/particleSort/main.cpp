// Headless checks of the particle sort (ParticleSort.h, particleSortKey in ParticleParams.h): the key orders view-space
// depths exactly as a float comparison does, the bitonic plan run with the CPU mirror of the shader's compare-exchange
// sorts like std::sort by key then slot for every size, dead entries last, equal depths keep one order, and the draw
// order puts alpha systems far to near before the additive ones. No engine, no GPU: ctest runs this.
#include "components/assets/particleSystems/ParticleParams.h"
#include "components/assets/particleSystems/ParticleSort.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <span>
#include <string>
#include <vector>

namespace {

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

  // A fixed-seed generator, so every run draws the same numbers
  class Rng {
  public:
    explicit Rng(const uint32_t seed)
      : m_state(seed)
    {
    }

    uint32_t nextBits()
    {
      m_state = m_state * 1664525u + 1013904223u;

      return m_state >> 8;
    }

    // In [low, high)
    float range(const float low,
                const float high)
    {
      return low + (high - low) * static_cast<float>(nextBits()) / 16777216.0f;
    }

    uint32_t below(const uint32_t limit)
    {
      return nextBits() % limit;
    }

  private:
    uint32_t m_state;
  };

  constexpr float INF = std::numeric_limits<float>::infinity();

  std::vector<float> sampleDepths(Rng& rng)
  {
    std::vector<float> depths { 0.0f, -0.0f, 1.0f, -1.0f, INF, -INF, 1e-38f, -1e-38f, 3.4e38f, -3.4e38f, 5.0f, 5.0f,
                                -5.0f, -5.0f };

    for (int i = 0; i < 400; ++i)
    {
      depths.push_back(rng.range(-100.0f, 100.0f));
      depths.push_back(rng.range(-1.0f, 1.0f) * 1e-3f);
    }

    return depths;
  }

  void testKeyOrder()
  {
    Rng rng(7);
    const std::vector<float> depths = sampleDepths(rng);
    bool ordered = true;
    bool equalKeys = true;

    for (const float a : depths)
    {
      for (const float b : depths)
      {
        const uint32_t keyA = vke::particleSortKey(a);
        const uint32_t keyB = vke::particleSortKey(b);

        ordered = ordered && (a < b) == (keyA < keyB);
        equalKeys = equalKeys && (a == b) == (keyA == keyB);
      }
    }

    check(ordered, "a smaller view depth, which is farther, has a smaller key");
    check(equalKeys, "equal depths, -0 and 0 included, have one key");

    // Sorting by key is sorting by depth, farthest (most negative) first
    std::vector<float> byKey = depths;
    std::vector<float> byDepth = depths;

    std::sort(byKey.begin(), byKey.end(), [](const float a, const float b) {
      return vke::particleSortKey(a) < vke::particleSortKey(b);
    });
    std::sort(byDepth.begin(), byDepth.end());

    check(std::equal(byKey.begin(), byKey.end(), byDepth.begin(), byDepth.end()),
          "sorting by key sorts by depth, farthest first");
    check(vke::particleSortKey(-10.0f) < vke::particleSortKey(-1.0f), "10 units ahead sorts before 1 unit ahead");
  }

  void testKeyLimits()
  {
    const uint32_t nan = vke::particleSortKey(std::numeric_limits<float>::quiet_NaN());
    const uint32_t negativeNan = vke::particleSortKey(-std::numeric_limits<float>::quiet_NaN());

    check(nan == negativeNan, "a NaN depth has one key whatever its sign");
    check(nan > vke::particleSortKey(INF), "a NaN depth sorts after every number");
    check(nan < vke::PARTICLE_SORT_DEAD_KEY, "and still before the dead entries");
    check(vke::particleSortKey(-INF) < vke::particleSortKey(-3.4e38f), "minus infinity is the farthest");
  }

  void testPlanShape()
  {
    const auto passes = [](const uint32_t n) {
      std::vector<vke::ParticleSortPass> list;

      vke::particleSortPasses(n, [&list](const vke::ParticleSortPass& pass) { list.push_back(pass); });

      return list;
    };

    check(passes(1).empty(), "one entry needs no pass");
    check(passes(2).size() == 1 && passes(512).size() == 1 && passes(512)[0].mode == vke::PARTICLE_SORT_MODE_LOCAL,
          "up to one block is one local sort");

    // 1024: the local sort, one global step of k = 1024 and its merge
    const auto small = passes(1024);

    check(small.size() == 3 && small[1].mode == vke::PARTICLE_SORT_MODE_GLOBAL && small[1].k == 1024 &&
          small[1].j == 512 && small[2].mode == vke::PARTICLE_SORT_MODE_MERGE && small[2].k == 1024,
          "1024 entries: local sort, one global step, one merge");

    // 4096: 1 + (1 + 1) + (2 + 1) + (3 + 1)
    check(passes(4096).size() == 10, "4096 entries take 10 passes");

    const auto last = passes(1u << 24);

    check(last.size() == 1 + 15 * 16 / 2 + 15, "2^24 entries take the planned passes");
  }

  void testGroupCounts()
  {
    check(vke::particleSortGroupCount(1) == 1 && vke::particleSortGroupCount(256) == 1 &&
          vke::particleSortGroupCount(512) == 1, "up to one block is one group");
    check(vke::particleSortGroupCount(1024) == 2 && vke::particleSortGroupCount(4096) == 8, "a group a block");
    check(vke::particleSortGroupCount(vke::particleSortCount(vke::MAX_PARTICLE_CAPACITY)) <= 65535,
          "the largest system sorts within the 65535 workgroups every device allows");
    check(vke::particleSortCount(1) == 1 && vke::particleSortCount(1000) == 1024 && vke::particleSortCount(1024) == 1024 &&
          vke::particleSortCount(1025) == 2048, "the sort runs over a power of two at least the capacity");
    check(vke::particleSortBufferBytes(1000) == 1024 * 8, "the sort list holds an entry for each of them");
  }

  std::vector<vke::ParticleSortEntry> randomEntries(Rng& rng,
                                                   const uint32_t n,
                                                   const uint32_t alive)
  {
    std::vector<vke::ParticleSortEntry> entries(n, { vke::PARTICLE_SORT_DEAD_KEY, 0 });

    for (uint32_t i = 0; i < alive; ++i)
    {
      // Few distinct values now and then, so equal keys meet
      const uint32_t key = (i % 3 == 0) ? vke::particleSortKey(static_cast<float>(rng.below(8)) - 4.0f)
                                        : vke::particleSortKey(rng.range(-50.0f, 50.0f));

      entries[i] = { key, rng.below(1u << 20) };
    }

    return entries;
  }

  bool byKeyThenSlot(const vke::ParticleSortEntry& a,
                     const vke::ParticleSortEntry& b)
  {
    return a.key != b.key ? a.key < b.key : a.index < b.index;
  }

  bool sameEntry(const vke::ParticleSortEntry& a,
                 const vke::ParticleSortEntry& b)
  {
    return a.key == b.key && a.index == b.index;
  }

  // Entries holds a power of two
  void sortEntries(std::vector<vke::ParticleSortEntry>& entries)
  {
    vke::particleSortPasses(static_cast<uint32_t>(entries.size()), [&entries](const vke::ParticleSortPass& pass) {
      vke::particleSortRunPass(entries, pass);
    });
  }

  bool sortsLikeStd(Rng& rng,
                    const uint32_t n,
                    const uint32_t alive)
  {
    std::vector<vke::ParticleSortEntry> entries = randomEntries(rng, n, alive);

    // Scrambled, so the dead entries are anywhere
    std::reverse(entries.begin(), entries.end());
    std::rotate(entries.begin(), entries.begin() + rng.below(n), entries.end());

    // The bitonic sort must give exactly the entries ordered by key, then slot
    std::vector<vke::ParticleSortEntry> expected = entries;

    std::sort(expected.begin(), expected.end(), byKeyThenSlot);

    sortEntries(entries);

    return std::equal(entries.begin(), entries.end(), expected.begin(), expected.end(), sameEntry);
  }

  void testSortsLikeStd()
  {
    Rng rng(11);

    for (const uint32_t n : { 1u, 2u, 4u, 256u, 512u, 1024u, 2048u, 4096u, 8192u })
    {
      bool allSorted = true;

      for (const uint32_t alive : { 0u, 1u, n / 2, n - 1, n, rng.below(n + 1), rng.below(n + 1) })
      {
        allSorted = allSorted && sortsLikeStd(rng, n, std::min(alive, n));
      }

      check(allSorted, "n = " + std::to_string(n) + " sorts like std::sort by key then slot, with dead entries last");
    }
  }

  // A burst from one point: every live particle at one depth, in slots that come out of the alive list in a different
  // order each frame. The sort must give one order, by slot, whatever order they arrive in.
  void testEqualDepthsBySlot()
  {
    Rng rng(13);
    constexpr uint32_t n = 2048;
    constexpr uint32_t alive = 1500;
    const uint32_t key = vke::particleSortKey(-12.5f);
    std::vector<uint32_t> slots(alive);

    for (uint32_t i = 0; i < alive; ++i)
    {
      slots[i] = i * 7 + 3;
    }

    std::vector<vke::ParticleSortEntry> first;
    bool sameEveryFrame = true;
    bool bySlot = true;

    for (int frame = 0; frame < 4; ++frame)
    {
      for (uint32_t i = alive - 1; i > 0; --i)
      {
        std::swap(slots[i], slots[rng.below(i + 1)]);
      }

      std::vector<vke::ParticleSortEntry> entries(n, { vke::PARTICLE_SORT_DEAD_KEY, 0 });

      for (uint32_t i = 0; i < alive; ++i)
      {
        entries[i] = { key, slots[i] };
      }

      sortEntries(entries);

      for (uint32_t i = 1; i < alive; ++i)
      {
        bySlot = bySlot && entries[i - 1].index < entries[i].index;
      }

      if (frame == 0)
      {
        first = entries;
      }

      sameEveryFrame = sameEveryFrame &&
                       std::equal(entries.begin(), entries.end(), first.begin(), first.end(), sameEntry);
    }

    check(bySlot, "particles at one depth are ordered by slot");
    check(sameEveryFrame, "and keep that order whatever order the alive list gives them in");
  }

  void testDeadEntriesLast()
  {
    Rng rng(5);
    constexpr uint32_t n = 2048;

    std::vector<vke::ParticleSortEntry> entries = randomEntries(rng, n, 700);

    vke::particleSortPasses(n, [&entries](const vke::ParticleSortPass& pass) {
      vke::particleSortRunPass(entries, pass);
    });

    const auto live = entries.begin() + 700;
    const bool liveFirst = std::all_of(entries.begin(), live, [](const vke::ParticleSortEntry& entry) {
      return entry.key < vke::PARTICLE_SORT_DEAD_KEY;
    });

    check(liveFirst && std::all_of(live, entries.end(), [](const vke::ParticleSortEntry& entry) {
      return entry.key == vke::PARTICLE_SORT_DEAD_KEY;
    }), "the live entries come first and the dead ones last");
  }

  void testCompareExchange()
  {
    std::array<vke::ParticleSortEntry, 4> entries { { { 9, 0 }, { 1, 1 }, { 5, 2 }, { 7, 3 } } };

    vke::particleBitonicCompareExchange(entries, 0, 1, 2);
    check(entries[0].key == 1 && entries[1].key == 9, "ascending when (i & k) == 0");

    vke::particleBitonicCompareExchange(entries, 3, 1, 2);
    check(entries[2].key == 5 && entries[3].key == 7, "the upper index of a pair does nothing");

    vke::particleBitonicCompareExchange(entries, 2, 1, 2);
    check(entries[2].key == 7 && entries[3].key == 5, "descending when (i & k) != 0");

    vke::particleBitonicCompareExchange(entries, 0, 2, 4);
    check(entries[0].key == 1 && entries[2].key == 7, "a pair at distance 2 in order stays");

    std::array<vke::ParticleSortEntry, 4> ties { { { 4, 9 }, { 4, 2 }, { 4, 3 }, { 4, 8 } } };

    vke::particleBitonicCompareExchange(ties, 0, 1, 2);
    check(ties[0].index == 2 && ties[1].index == 9, "equal keys ascend by slot");

    vke::particleBitonicCompareExchange(ties, 2, 1, 2);
    check(ties[2].index == 8 && ties[3].index == 3, "and descend by slot when the pair descends");

    check(!vke::particleSortsAfter({ 4, 2 }, { 4, 2 }) && vke::particleSortsAfter({ 5, 0 }, { 4, 9 }) &&
          vke::particleSortsAfter({ 4, 3 }, { 4, 2 }), "the key decides first, then the slot");
  }

  void testDrawOrder()
  {
    const std::array<vke::ParticleDrawItem, 7> items { {
      { false, 5.0f }, { true, 1.0f }, { false, 9.0f }, { true, 20.0f }, { false, 5.0f }, { false, 1.0f },
      { true, 3.0f }
    } };
    std::array<uint32_t, 7> order {};

    vke::particleSystemDrawOrder(items, order);

    check((order == std::array<uint32_t, 7> { 2, 0, 4, 5, 1, 3, 6 }),
          "alpha systems far to near (ties in submission order), then additive ones in submission order");

    std::array<vke::ParticleDrawItem, 3> withNan { { { false, 1.0f }, { false, std::nanf("") }, { false, 2.0f } } };
    std::array<uint32_t, 3> nanOrder {};

    vke::particleSystemDrawOrder(withNan, nanOrder);
    check((nanOrder == std::array<uint32_t, 3> { 2, 0, 1 }), "a NaN distance draws last");

    vke::particleSystemDrawOrder({}, std::span<uint32_t> {});
    check(true, "no systems is no order");
  }
}

int main()
{
  testKeyOrder();
  testKeyLimits();
  testPlanShape();
  testGroupCounts();
  testSortsLikeStd();
  testDeadEntriesLast();
  testEqualDepthsBySlot();
  testCompareExchange();
  testDrawOrder();

  std::cout << g_checks << " checks, " << g_failures << " failures\n";

  return g_failures == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
