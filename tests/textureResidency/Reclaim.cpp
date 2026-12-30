#include "Check.h"
#include "Device.h"
#include "components/assets/residency/ResidencyPolicy.h"
#include <algorithm>
#include <cstdint>
#include <string>

namespace {

  uint64_t residentBytes(const Device& device)
  {
    uint64_t bytes = 0;

    for (const Device::Texture& texture : device.textures)
    {
      bytes += Device::bytesOf(texture.resident);
    }

    return bytes;
  }

  // Textures are loaded first, then other things that need their memory, before anything is drawn
  void checkBeforeFirstFrame()
  {
    Device device(8000 * mebibyte);

    for (int i = 0; i < 40; ++i)
    {
      device.load();
    }

    const uint64_t before = residentBytes(device);
    const uint64_t freed = device.planner.reclaim(100 * mebibyte, device);

    check(freed >= 100 * mebibyte && freed < 200 * mebibyte, "what is asked for is free at once, and little more");
    check(before - residentBytes(device) == freed, "as much as it says");
    check(std::ranges::all_of(device.textures, [](const auto& t) { return t.resident >= allLevels - 1; }),
          "from all alike");

    device.planner.reclaim(2500 * mebibyte, device);
    check(std::ranges::all_of(device.textures, [](const auto& t) { return t.resident >= allLevels - 2; }),
          "also when it is a lot");

    device.demandAll(allLevels);
    device.runUntilMet(1000);
    check(device.allMeetDemand(), "with room for all they have everything back once it is drawn");
    check(device.framesOverBudget == 0, "and what is counted is still right");
  }

  // Again and again, for more than there is
  void checkToTheFloor()
  {
    Device device(4000 * mebibyte);

    for (int i = 0; i < 20; ++i)
    {
      device.load();
    }

    device.planner.setControl(0, vke::ResidencyControl::pinned);
    device.planner.setControl(1, vke::ResidencyControl::application);
    device.textures[2].fixed = true;

    int calls = 0;

    while (device.planner.reclaim(400 * mebibyte, device) > 0 && calls < 100)
    {
      ++calls;
    }

    check(calls < 20, "asking for more ends (" + std::to_string(calls) + " times)");
    check(std::ranges::all_of(device.textures.begin() + 3, device.textures.end(), [](const auto& t) {
      return t.resident == floorLevels;
    }), "with all at the floor");
    check(std::ranges::all_of(device.textures.begin(), device.textures.begin() + 3, [](const auto& t) {
      return t.resident == allLevels;
    }), "but what is pinned, the application's or cannot lose any");
  }

  // Between two frames, with some textures on their way to more levels and some to fewer
  void checkDuringChanges()
  {
    Device device(4000 * mebibyte, 500 * mebibyte);
    device.loadScene(40);
    lookFrom(device, 100.0f, 12.0f);

    for (int round = 0; round < 40; ++round)
    {
      lookFrom(device, 12.0f * static_cast<float>(round), 12.0f);
      device.run(7);
      device.planner.reclaim(static_cast<uint64_t>(round) * 20 * mebibyte, device);
    }

    device.run(1500);
    device.resetCounts();
    device.run(500);
    check(device.framesOverBudget == 0, "memory taken in the middle of changes leaves the count right");
    check(device.changes() == 0, "and the textures come to rest");
    check(device.allMeetDemand(), "with what they show");
  }

  // Were what it took not counted, more of it would seem to be free each time
  void checkCountAfterwards()
  {
    Device device(3000 * mebibyte, 500 * mebibyte);
    device.loadScene(60);
    device.demandAll(allLevels);
    device.run(1500);

    for (int round = 0; round < 10; ++round)
    {
      device.planner.reclaim(300 * mebibyte, device);
      device.run(600);
    }

    check(device.used() <= vke::residencyMarks(3000 * mebibyte).high,
          "after memory was taken many times textures still keep to the mark");
  }

  // What is drawn counts, not only what is there
  void checkNeeded()
  {
    Device device(4000 * mebibyte);

    for (int i = 0; i < 20; ++i)
    {
      device.load();
      device.textures.back().demanded = i < 10 ? allLevels : 0;
    }

    device.run(200);
    device.planner.reclaim(800 * mebibyte, device);
    check(std::ranges::all_of(device.textures.begin(), device.textures.begin() + 10, [](const auto& t) {
      return t.resident == allLevels;
    }), "what nothing draws gives way before what a view shows");
  }

} // namespace

void checkReclaim()
{
  checkBeforeFirstFrame();
  checkToTheFloor();
  checkDuringChanges();
  checkCountAfterwards();
  checkNeeded();
}
