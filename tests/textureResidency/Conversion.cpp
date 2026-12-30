#include "Check.h"
#include "Device.h"
#include "components/assets/residency/ResidencyPolicy.h"
#include <algorithm>
#include <cstdint>
#include <string>

namespace {

  bool allConverted(const Device& device)
  {
    return std::ranges::all_of(device.textures, [](const auto& t) { return t.gone || t.times == 1; });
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

    device.textures[1].refuses = Failure::none;
    framesUntilConverted(device, 5000);
    check(allConverted(device), "until it is tried again");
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
}
