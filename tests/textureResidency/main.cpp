// Headless checks of which mip levels textures are found to need (TextureDemand.h, UvDensity.h, SlotDemand.h) and of
// which they are given within the memory budget (ResidencyPolicy.h, ResidencyPlanner.h). No engine, no GPU: ctest runs
// this.
#include "Check.h"
#include "components/assets/residency/ResidencyPolicy.h"
#include <cstdint>
#include <cstdlib>
#include <iostream>

namespace {

  int g_checks = 0;
  int g_failures = 0;

  constexpr uint64_t mebibyte = 1024 * 1024;

  constexpr vke::ResidencySize size { .bytes = 64 * mebibyte, .levels = 13, .maxLevels = 13, .floorLevels = 7 };

  vke::HeldDemand demandOf(const uint8_t levels,
                           const bool seen = true)
  {
    vke::HeldDemand demand;
    demand.levels = levels;
    demand.seen = seen;
    demand.fresh = false;

    return demand;
  }

  void checkGoals()
  {
    check(size.bytesOf(13) == 64 * mebibyte && size.bytesOf(12) == 16 * mebibyte,
          "each level is a quarter of the next");

    const vke::ResidencySize mesh { .bytes = 64 * mebibyte, .levels = 4, .maxLevels = 4, .floorLevels = 1,
                                   .stepShift = 1 };
    check(mesh.bytesOf(3) == 32 * mebibyte, "or a half, for another kind of asset");

    check(vke::residencyGoal(size, demandOf(10), 0) == 11, "one level is held ahead of the demand");
    check(vke::residencyGoal(size, demandOf(13), 0) == 13, "but no more than there are");
    check(vke::residencyGoal(size, demandOf(10), 1) == 10, "the first level withheld is the one ahead");
    check(vke::residencyGoal(size, demandOf(10), 3) == 8, "the next are missing");
    check(vke::residencyGoal(size, demandOf(10, false), 1) == 9, "what no view shows goes without one more");
    check(vke::residencyGoal(size, demandOf(10, false), 0) == 11, "unless there is room for all");
    check(vke::residencyGoal(size, demandOf(3), 0) == 7, "never less than the floor");
    check(vke::residencyGoal(size, demandOf(10), 16) == 7, "however much is withheld");
    check(vke::residencyGoal(size, demandOf(0), 0) == 7, "the floor is all that something not drawn needs");
  }

  void checkHeldDemand()
  {
    vke::HeldDemand demand;
    demand.levels = 13;

    demand.note(0, false, 10);
    check(demand.levels == 13, "a new texture counts as needing what it came with");

    demand.note(9, true, 11);
    check(demand.levels == 9 && demand.seen, "until something draws it");

    demand.note(12, true, 12);
    check(demand.levels == 12, "a finer demand counts at once");

    demand.note(8, true, 12 + vke::s_demandHoldFrames);
    check(demand.levels == 12, "a coarser one not yet");

    demand.note(8, false, 13 + vke::s_demandHoldFrames);
    check(demand.levels == 8 && demand.seen, "but after a while");

    demand.note(8, false, 200);
    check(demand.levels == 8 && !demand.seen, "and what is out of view for long is no longer seen");

    demand.note(0, false, 201 + vke::s_demandHoldFrames);
    check(demand.levels == 0, "nothing drawn for a while needs nothing");

  }

  void checkReservedDemand()
  {
    constexpr uint64_t end = 1000 + vke::s_preloadHoldFrames;

    vke::HeldDemand demand;
    demand.levels = 13;
    demand.reserve(11, 1000);
    check(demand.levels == 11, "what is preloaded says more than what a texture came with");

    demand.note(9, true, 1100);
    demand.note(9, true, end);
    check(demand.levels == 11, "it keeps those levels though it shows fewer");

    demand.note(13, true, end);
    demand.note(9, true, end + vke::s_demandHoldFrames + 1);
    check(demand.levels == 9, "for their time");

    demand = demandOf(12);
    demand.levelsFrame = 2000;
    demand.reserve(10, 2000);
    check(demand.levels == 12, "fewer levels than it shows take nothing away");

    demand.note(0, false, 2100);
    check(demand.levels == 10, "and are kept when it shows none");
    check(vke::residencyGoal(size, demand, 2) == 9, "as if a view showed them");

    demand.reserve(8, 2200);
    demand.note(0, false, 2000 + vke::s_preloadHoldFrames + 100);
    check(demand.levels == 10, "a second preload does not shorten the first");
  }

  void checkOrder()
  {
    vke::FirstCandidates<vke::ShrinksBefore, 3> shrinks;

    shrinks.add({ .index = 0, .levels = 1, .demandFrame = 1 });
    shrinks.add({ .index = 1, .levels = 3, .demandFrame = 9 });
    shrinks.add({ .index = 2, .levels = 2, .demandFrame = 5 });
    shrinks.add({ .index = 3, .levels = 3, .demandFrame = 4 });
    shrinks.add({ .index = 4, .levels = 1, .demandFrame = 0 });

    const auto* first = shrinks.begin();
    check(shrinks.end() - first == 3 && first[0].index == 3 && first[1].index == 1 && first[2].index == 2,
          "the most to spare shrinks first, then what was needed the longest ago");

    vke::FirstCandidates<vke::RefinesBefore, 2> refines;

    refines.add({ .index = 0, .levels = 5 });
    refines.add({ .index = 1, .levels = 1, .visible = true, .seen = true });
    refines.add({ .index = 2, .levels = 2, .visible = true, .seen = true });

    check(refines.begin()[0].index == 2 && refines.begin()[1].index == 1, "what shows its lack is refined first");

    refines.clear();
    refines.add({ .index = 0, .levels = 0, .extra = true, .visible = true, .seen = true });
    refines.add({ .index = 1, .levels = 1 });
    check(refines.begin()[0].index == 1, "and what is left of the budget is shared out last");
  }

  void checkWithheld()
  {
    vke::ResidencyTotals totals;

    for (int i = 0; i < 10; ++i)
    {
      totals.add(size, demandOf(13), 0);
    }

    // 640 MiB, the same with only the level ahead withheld, then 160
    check(vke::refineStep(9, 10) == 10 && vke::refineStep(9, 11) == 11, "one or two levels are added at once");
    check(vke::refineStep(6, 11) == 10 && vke::refineStep(8, 11) == 10, "of more the largest is added last");

    check(vke::nextWithheldLevels(totals, 0, 700 * mebibyte, 600 * mebibyte, true) == 0,
          "nothing is withheld that fits");
    check(vke::nextWithheldLevels(totals, 0, 200 * mebibyte, 150 * mebibyte, true) == 2, "and enough of what does not");
    check(vke::nextWithheldLevels(totals, 2, 700 * mebibyte, 630 * mebibyte, true) == 2,
          "it takes more room to give back");
    check(vke::nextWithheldLevels(totals, 2, 700 * mebibyte, 650 * mebibyte, true) == 0,
          "then all that fits at once, and nothing that changes nothing");
    check(vke::nextWithheldLevels(totals, 6, 200 * mebibyte, 170 * mebibyte, true) == 2, "or some of it");
    check(vke::nextWithheldLevels(totals, 2, 700 * mebibyte, 650 * mebibyte, false) == 2, "and not too soon");

    totals.addFixed(1000 * mebibyte);
    check(vke::nextWithheldLevels(totals, 0, 700 * mebibyte, 600 * mebibyte, true) == 7,
          "what cannot fit goes down to the floor, and no further");
  }

  // A scene of seven times the budget
  void checkUse()
  {
    check(vke::residencyUsedBytes(500, 100, 2000) == 400, "what is spare for textures is not in use");
    check(vke::residencyUsedBytes(500, 300, 2000) == 300, "up to a tenth of the budget");
    check(vke::residencyUsedBytes(50, 100, 2000) == 0, "and no more than there is");
  }

  void checkLoading()
  {
    constexpr uint64_t budget = 1000 * mebibyte;
    uint64_t used = 100 * mebibyte;
    uint32_t whole = 0;

    for (int i = 0; i < 100; ++i)
    {
      const uint64_t allowed = vke::residencyLoadBytes(used, budget);
      uint32_t levels = size.maxLevels;

      while (levels > size.floorLevels && size.bytesOf(levels) > allowed)
      {
        --levels;
      }

      whole += levels == size.maxLevels ? 1 : 0;
      used += size.bytesOf(levels);
    }

    check(whole == 12, "textures load whole up to the high mark");
    check(used < budget, "and coarser from there, so that what is left lasts");
    check(vke::residencyLoadBytes(2 * budget, budget) == 0, "past it there is nothing to take");
  }

} // namespace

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

int main()
{
  checkGoals();
  checkHeldDemand();
  checkReservedDemand();
  checkOrder();
  checkWithheld();
  checkUse();
  checkLoading();
  checkDemand();
  checkSlotDemands();
  checkPlanner();
  checkPressureChanges();
  checkManyTextures();
  checkReclaim();
  checkConversion();

  if (g_failures > 0)
  {
    std::cout << g_failures << " of " << g_checks << " checks failed\n";
    return EXIT_FAILURE;
  }

  std::cout << g_checks << " checks passed\n";
  return EXIT_SUCCESS;
}
