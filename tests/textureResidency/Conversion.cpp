#include "Check.h"
#include "Device.h"
#include "components/assets/residency/ResidencyPolicy.h"
#include <algorithm>
#include <cstdint>
#include <string>

namespace {

  bool allConverted(const Device& device)
  {
    return device.unconverted() == 0;
  }

  uint64_t highMark(const uint64_t budget)
  {
    return vke::residencyMarks(budget).high;
  }

  std::string usedOf(const Device& device)
  {
    return " (" + std::to_string(device.used() / mebibyte) + " MiB used)";
  }

  uint64_t textureBytes(const Device& device)
  {
    uint64_t bytes = 0;

    for (const Device::Texture& texture : device.textures)
    {
      bytes += texture.gone ? 0 : Device::bytesOf(texture);
    }

    return bytes;
  }

  int framesUntilConverted(Device& device,
                           const int most)
  {
    int frames = 0;

    while (!allConverted(device) && frames < most)
    {
      device.frame();
      ++frames;
    }

    return frames;
  }

  // In the simulation a converted texture takes wholeBytes, and one that is not several times as much
  void checkRoomForAll()
  {
    Device device(100000 * mebibyte);
    device.loadUnconverted(20, 4);

    check(textureBytes(device) == 20 * 4 * wholeBytes, "with room for them textures load whole as they are");

    const int frames = framesUntilConverted(device, 2000);
    check(allConverted(device), "and are converted (" + std::to_string(frames) + " frames)");
    check(std::ranges::all_of(device.textures, [](const auto& t) { return t.resident == allLevels; }),
          "with the levels they had");
    check(textureBytes(device) == 20 * wholeBytes, "which takes less from then on");
    check(device.framesOverBudget == 0, "and never too much");

    device.resetCounts();
    device.run(300);
    check(device.changes() == 0, "then nothing changes any more");
  }

  void checkShortOfMemory()
  {
    constexpr uint64_t budget = 3000 * mebibyte;
    Device device(budget, 200 * mebibyte);

    device.loadUnconverted(25, 8);
    check(device.used() <= budget / 2 + budget / 10, "what does not fit as it is loads with fewer levels");
    check(std::ranges::any_of(device.textures, [](const auto& t) { return t.resident < allLevels; }), "as some do here");

    device.demandAll(allLevels);
    device.runUntilMet(3000);
    check(device.allMeetDemand(), "what is short of levels gains them converted, where all fit so");
    framesUntilConverted(device, 3000);
    check(allConverted(device), "and so are the rest");
    check(device.framesOverBudget == 0, "within the budget all the time");
    device.run(400);
    device.resetCounts();
    device.run(300);
    check(device.changes() == 0, "and then they come to rest");
  }

  // Half of them stay as they are, as small ones and those of the other kind do
  void checkMixed()
  {
    constexpr uint64_t budget = 4000 * mebibyte;
    Device device(budget, 300 * mebibyte);

    device.loadScene(20);
    device.loadUnconverted(20, 4);

    for (int round = 0; round < 60; ++round)
    {
      lookFrom(device, 12.0f * static_cast<float>(round), 12.0f);
      device.run(20);

      // Between two frames, while some are being converted
      device.planner.reclaim(static_cast<uint64_t>(round % 7) * 20 * mebibyte, device);
      device.textures[static_cast<size_t>(20 + round % 5)].gone = round > 40;
    }

    framesUntilConverted(device, 3000);
    device.run(1500);
    check(allConverted(device), "conversions that were interrupted are begun again");
    check(device.allMeetDemand(), "with all that is shown there");

    device.resetCounts();
    device.run(500);
    check(device.changes() == 0 && device.framesOverBudget == 0, "and what each takes counted right in the end");

    // Were the count off, this would take too much or too little
    device.demandAll(allLevels - 1);
    device.run(1000);
    const uint64_t before = textureBytes(device);
    const uint64_t freed = device.planner.reclaim(200 * mebibyte, device);
    check(before - textureBytes(device) == freed && freed >= 200 * mebibyte, "as what is taken away says");
  }

  void checkFailures()
  {
    Device device(100000 * mebibyte);
    device.loadUnconverted(3, 4);
    device.textures[1].refuses = Failure::memory;

    device.run(100);
    check(device.textures[0].times == 1 && device.textures[2].times == 1, "a conversion that fails holds up no other");
    check(device.textures[1].times == 4 && device.textures[1].resident == allLevels, "and leaves its texture as it was");

    // Tried again it finds its file gone, and later there again
    device.textures[1].refuses = Failure::source;
    device.run(400);
    check(device.planner.getItem(1).unreadable, "also with another failure");

    device.textures[1].refuses = Failure::none;
    framesUntilConverted(device, 5000);
    device.run(1);
    check(allConverted(device), "until it is tried again");
    check(!device.planner.getItem(1).unreadable, "after which its source counts as there");
    check(device.planner.getItem(1).failures == 0, "and the failures as none");
  }

  void checkOthersControl()
  {
    Device device(100000 * mebibyte);
    device.loadUnconverted(2, 4);
    device.planner.setControl(0, vke::ResidencyControl::application);
    device.planner.requestLevels(0, 9, device);
    device.planner.setControl(1, vke::ResidencyControl::pinned);

    device.run(3);
    check(device.textures[0].resident == 9 && device.textures[0].times == 4, "levels are given up at once, as they are");
    framesUntilConverted(device, 200);
    check(allConverted(device), "what the application holds or pins is converted too");
    check(device.textures[0].resident == 9 && device.textures[1].resident == allLevels, "with the levels it is to have");
  }

  // Another process takes memory while textures wait
  void checkBudgetFalls()
  {
    constexpr uint64_t budget = 1800 * mebibyte;
    Device device(4096 * mebibyte, 400 * mebibyte);

    device.loadUnconverted(12, 8);
    device.demandAll(allLevels);
    device.setBudget(budget);
    device.run(20);
    check(device.planner.getItem(0).targetLevels == allLevels, "past the budget no levels go that need not");

    device.run(2000);
    check(device.used() <= highMark(budget), "but textures are converted until it is kept" + usedOf(device));
    check(allConverted(device), "all of them");
    check(device.allMeetDemand(), "with all that is shown, as it fits so");

    device.resetCounts();
    device.run(300);
    check(device.changes() == 0 && device.framesOverBudget == 0, "and they come to rest");
  }

  // The same while nothing is drawn but one that lacks levels, so all others have some to spare
  void checkNothingGoesNeedlessly()
  {
    constexpr uint64_t budget = 1800 * mebibyte;
    Device device(4096 * mebibyte, 400 * mebibyte);

    // The last lacks a level
    for (uint32_t i = 0; i < 12; ++i)
    {
      device.load(i < 11 ? allLevels : allLevels - 1, allLevels, 8);
    }

    device.textures.back().demanded = allLevels;

    // The application's, which take less later too
    for (uint32_t i = 0; i < 4; ++i)
    {
      device.planner.setControl(i, vke::ResidencyControl::application);
    }

    uint32_t withheld = 0;
    device.setBudget(budget);
    device.run(1000, [&](int) { withheld = std::max(withheld, device.statistics.withheldLevels); });

    int shrinks = 0;

    for (const Device::Texture& texture : device.textures)
    {
      shrinks += texture.shrinks;
    }

    check(allConverted(device) && device.used() <= highMark(budget), "where converting all is enough");
    check(shrinks == 0, "none loses a level for it (" + std::to_string(shrinks) + " did)");
    check(withheld == 0, "nor is any withheld");
    check(device.allMeetDemand(), "and the one gains its own");
  }

  // Past the budget for good, as when others take most of it
  void checkManyPastBudget()
  {
    constexpr int count = 40;
    Device device(1000 * mebibyte, 400 * mebibyte);

    for (int i = 0; i < count; ++i)
    {
      device.load(allLevels - 1, allLevels - 1, 8);
    }

    int frames = 0;

    for (; frames < 3000 && !allConverted(device); ++frames)
    {
      device.frame(false);
    }

    check(allConverted(device), "all are converted past the budget");
    check(frames < count * 12 / 2, "a few at a time (" + std::to_string(frames) + " frames)");
  }

  // While a view shows one with levels missing, which conversions must not hold up
  void checkOneByOneWhileLacking()
  {
    constexpr uint64_t budget = 1000 * mebibyte;
    Device device(budget, 100 * mebibyte);

    for (int i = 0; i < 30; ++i)
    {
      device.load(allLevels - 1, allLevels - 1, 8);
    }

    device.demandAll(allLevels - 1);
    const uint32_t lacking = device.load(floorLevels, allLevels, 8);
    device.textures[lacking].demanded = allLevels;
    device.textures[lacking].refuses = Failure::memory;

    int64_t most = 0;

    device.run(1000, [&](int) {
      const auto converting = std::ranges::count_if(device.textures, [](const Device::Texture& texture) {
        return texture.framesLeft > 0 && texture.target == allLevels - 1;
      });

      // Several may fit once enough are done
      most = device.used() > budget + wholeBytes ? std::max<int64_t>(most, converting) : most;
    });

    check(most == 1, "past the budget one is converted at a time while another lacks levels");
    check(device.unconverted() == 1, "until all but that one are");
  }

  // They lack a level, which they would only get converted
  void checkLackingLevels()
  {
    constexpr uint64_t budget = 1500 * mebibyte;
    Device device(budget, 800 * mebibyte);

    for (int i = 0; i < 5; ++i)
    {
      device.load(allLevels - 1, allLevels, 8);
      device.textures.back().refuses = Failure::memory;
    }

    device.demandAll(allLevels);
    device.run(1000);
    check(device.used() <= highMark(budget), "levels that cannot come do not hide what is there" + usedOf(device));
  }

  // Nothing can be converted, but levels can go
  void checkSourcesGone(const Failure failure)
  {
    constexpr uint64_t budget = 2600 * mebibyte;
    Device device(4096 * mebibyte, 400 * mebibyte);

    for (int i = 0; i < 5; ++i)
    {
      device.load(allLevels, allLevels, 8);
      device.textures.back().refuses = failure;
    }

    // Has no more to give than the others, but a use for it
    device.planner.setControl(0, vke::ResidencyControl::pinned);
    device.demandAll(allLevels);
    device.setBudget(budget);
    device.run(3000);

    check(device.used() <= highMark(budget), "what cannot be converted counts as it is" + usedOf(device));
    check(device.unconverted() == 5 && device.textures[0].resident == allLevels, "and is as it was but for its levels");
    check(std::ranges::all_of(device.textures, [](const auto& t) { return t.resident + 2 >= allLevels; }),
          "of which it loses no more than it must");

    device.resetCounts();
    device.run(300);
    check(device.changes() == 0, "once");

    for (Device::Texture& texture : device.textures)
    {
      texture.refuses = Failure::none;
    }

    device.run(9000);
    check(allConverted(device) && device.allMeetDemand(), "it is converted with all of them once it can be");
  }

  // Not even one converted texture finds memory beside what it replaces
  void checkNoRoomBeside()
  {
    constexpr uint64_t budget = 2000 * mebibyte;
    Device device(4096 * mebibyte, 400 * mebibyte);

    for (int i = 0; i < 4; ++i)
    {
      device.load(allLevels, allLevels, 8);
    }

    device.demandAll(allLevels);
    device.setBudget(budget);
    device.largestImage = wholeBytes / 2;
    device.run(1500);

    check(device.used() <= highMark(budget), "without memory for a converted texture levels go first" + usedOf(device));
    check(device.unconverted() < 4, "until there is enough to convert some");

    device.largestImage = UINT64_MAX;
    device.run(9000);
    check(allConverted(device) && device.allMeetDemand(), "and all have them again once there is more");
  }

  // Nothing decides, so nothing but conversions can free memory
  void checkWithoutResidency()
  {
    constexpr uint64_t budget = 4096 * mebibyte;
    Device device(budget, 400 * mebibyte);

    for (int i = 0; i < 9; ++i)
    {
      device.load(allLevels, allLevels, 8);
    }

    // For a while
    device.textures[4].refuses = Failure::memory;
    device.textures[5].refuses = Failure::source;

    const auto run = [&device](const int frames) {
      for (int i = 0; i < frames; ++i)
      {
        device.frame(false);
      }
    };

    check(device.used() > budget, "loaded past the budget");
    run(600);
    check(device.used() <= highMark(budget), "with residency off textures are converted too" + usedOf(device));
    check(device.unconverted() == 2, "but those that fail");

    device.textures[4].refuses = Failure::none;
    device.textures[5].refuses = Failure::none;
    run(2000);
    check(allConverted(device), "which are tried again");
    check(std::ranges::all_of(device.textures, [](const auto& t) { return t.resident == allLevels; }),
          "and none has lost levels");
  }

  // As when a file was locked for a moment
  void checkRetriesWithoutResidency(const Failure failure)
  {
    Device device(100000 * mebibyte);
    device.loadUnconverted(2, 4);
    device.textures[0].refuses = failure;

    int frames = 0;

    for (; frames < 3000 && !allConverted(device); ++frames)
    {
      device.textures[0].refuses = frames < 50 ? failure : Failure::none;
      device.frame(false);
    }

    check(allConverted(device), "with residency off a conversion that failed is tried again");
    check(frames > static_cast<int>(vke::s_refineRetryFrames), "but not at once");
  }

  // Of the size of the floor, twice as large as converted
  void checkTooSmallToConvert()
  {
    Device device(100000 * mebibyte);
    const uint32_t index = device.load(floorLevels, allLevels, 2);

    device.run(300);
    check(device.textures[index].times == 2, "what saves next to nothing is not converted");
    check(!device.planner.convert(index, device), "nor asked for again");

    device.demandAll(allLevels - 2);
    device.runUntilMet(300);
    check(device.allMeetDemand() && device.textures[index].times == 1, "until it needs more levels");
  }

  // A floor that stays unconverted takes more than a level above it that comes converted
  void checkFloorsUnconverted()
  {
    constexpr vke::ResidencySize size {
      .bytes = wholeBytes,
      .levels = allLevels,
      .maxLevels = allLevels,
      .floorLevels = floorLevels
    };
    vke::HeldDemand demand;
    demand.note(allLevels, true, 1);

    vke::ResidencyTotals totals;
    totals.add(size, demand, 0, { .count = floorLevels, .times = 8 });

    const uint32_t withheld = vke::fewestWithheldLevels(totals, 0);

    check(vke::residencyGoal(size, demand, withheld) == floorLevels, "without room everything goes down to its floor");
  }

  void checkInterimLoading()
  {
    constexpr uint64_t budget = 4096 * mebibyte;

    check(vke::residencyInterimBytes(0, budget) == budget / 2, "half of the budget is for what is not converted yet");
    check(vke::residencyInterimBytes(budget / 2, budget) == 2 * mebibyte, "past it each gets a little");
    check(vke::residencyInterimBytes(2 * budget, budget) == 0, "and beyond the budget nothing");
  }

} // namespace

void checkConversion()
{
  checkInterimLoading();
  checkRoomForAll();
  checkShortOfMemory();
  checkMixed();
  checkFailures();
  checkOthersControl();
  checkBudgetFalls();
  checkNothingGoesNeedlessly();
  checkManyPastBudget();
  checkOneByOneWhileLacking();
  checkLackingLevels();
  checkSourcesGone(Failure::source);
  checkSourcesGone(Failure::memory);
  checkNoRoomBeside();
  checkWithoutResidency();
  checkRetriesWithoutResidency(Failure::memory);
  checkRetriesWithoutResidency(Failure::source);
  checkTooSmallToConvert();
  checkFloorsUnconverted();
}
