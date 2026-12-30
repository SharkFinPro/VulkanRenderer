#include "Check.h"
#include "components/assets/objects/ModelStreaming.h"
#include "components/assets/residency/PendingAssets.h"
#include "utilities/GeometryDemand.h"
#include <cstdint>
#include <memory>
#include <vector>

namespace {

  // What becomes of a change when another level is asked for. Levels are by their finest.
  void checkRetarget()
  {
    check(vke::leadsTo(4, 2, 0, false), "a change that waits takes any target on its side");
    check(vke::leadsTo(4, 1, 3, false), "a nearer one too");
    check(!vke::leadsTo(4, 2, 4, false), "but not to stay as it is");
    check(!vke::leadsTo(4, 2, 6, false), "nor the other way");
    check(vke::leadsTo(4, 2, 0, true), "one that reads goes on when more is asked for");
    check(!vke::leadsTo(4, 1, 3, true), "but not with more than is asked for now");
    check(vke::leadsTo(1, 3, 5, true), "and the same for fewer levels");
    check(!vke::leadsTo(1, 5, 3, true), "which must not take away more than was asked");
  }

  void checkShrinkGate()
  {
    vke::ShrinkGate gate;
    gate.beginFrame();
    check(gate.allows(false, 1000), "a change begins at once");

    gate.refuse(1000);
    check(!gate.allows(false, 1000), "without memory for one as large ones wait");
    check(gate.allows(false, 999), "while a smaller one may try");
    check(gate.allows(true, 5000), "and one that has its buffers goes on");

    gate.beginFrame();
    check(!gate.allows(false, 1), "then all that have none wait");
    check(gate.allows(true, 5000), "but not the one that does");
  }

  // The frames until a change may begin again
  uint32_t waitOf(vke::ShrinkGate& gate)
  {
    uint32_t frames = 0;

    for (; frames < 1000 && !gate.allows(false, 1); ++frames)
    {
      gate.beginFrame();
    }

    return frames;
  }

  void checkShrinkRetry()
  {
    vke::ShrinkGate gate;
    uint32_t last = 0;
    bool longer = true;

    for (int i = 0; i < 4; ++i)
    {
      gate.beginFrame();
      static_cast<void>(waitOf(gate));
      // As a change does whose first parts went through before one did not: that is no success
      gate.refuse(1000);
      gate.refuse(500);
      gate.beginFrame();

      const uint32_t wait = waitOf(gate);
      longer = longer && wait > last;
      last = wait;
    }

    check(longer, "each failure in a row waits longer, however many changes failed in its frame");

    gate.refuse(1000);
    gate.complete();
    gate.beginFrame();
    check(gate.allows(false, 1), "until one is complete");
  }

  void checkBuildBudget()
  {
    vke::BuildBudget budget;
    budget.beginFrame();
    check(budget.allows(4'000'000), "the first build of a frame may be any size");

    budget.take(200'000);
    check(budget.allows(50'000), "more fit beside it up to the limit");
    check(!budget.allows(50'001), "and no further");

    budget.beginFrame();
    check(budget.allows(50'001), "the next frame has its own");
  }

  // Which asset is waited for must not depend on its index, which goes to another once it is released
  void checkPending()
  {
    struct Asset {
      uint32_t index = 0;
      bool ready = false;
    };

    vke::PendingAssets<Asset> pending;
    std::vector<std::shared_ptr<Asset>> assets;

    for (uint32_t i = 0; i < 20; ++i)
    {
      assets.push_back(std::make_shared<Asset>(Asset { .index = i }));
      pending.add(assets.back());
    }

    // One takes the place and the index of another
    assets[7] = std::make_shared<Asset>(Asset { .index = 7, .ready = true });

    uint32_t others = 0;
    const auto waits = [&](const Asset& asset) {
      others += asset.ready ? 1 : 0;
      return true;
    };

    for (int i = 0; i < 40; ++i)
    {
      pending.look(waits);
    }

    check(others == 0, "one that took the index of another is not taken for it");
    check(pending.size() == 19, "which is forgotten though nothing is ready");

    assets[3]->ready = true;

    for (int i = 0; i < 40; ++i)
    {
      pending.look([](const Asset& asset) { return !asset.ready; });
    }

    check(pending.size() == 18, "one that is ready is not looked at again");

    assets.clear();

    for (int i = 0; i < 40; ++i)
    {
      pending.look(waits);
    }

    check(pending.size() == 0, "and none stays that is gone");
    pending.look(waits);
  }

  void checkPickedLevel()
  {
    check(vke::pickedLevel(0) == 0, "a pick is of the model itself whenever that is resident");
    check(vke::pickedLevel(3) == 3, "else of the finest level that is");
  }

} // namespace

void checkStreaming()
{
  checkRetarget();
  checkShrinkGate();
  checkShrinkRetry();
  checkBuildBudget();
  checkPending();
  checkPickedLevel();
}
