#include "Check.h"
#include "Device.h"
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <random>
#include <string>
#include <vector>

namespace {

  uint32_t leastResident(const Device& device)
  {
    return std::ranges::min_element(device.textures, {}, &Device::Texture::resident)->resident;
  }

  // Runs the device and returns the fewest levels a texture had meanwhile
  uint32_t leastResidentOver(Device& device,
                             const int frames)
  {
    uint32_t least = allLevels;

    device.run(frames, [&](int) { least = std::min(least, leastResident(device)); });

    return least;
  }

  // Another process starts and is gone after a second
  void checkShortSqueeze(const uint64_t squeezedBudget)
  {
    constexpr uint64_t uploads = 16 * mebibyte;

    Device device(4000 * mebibyte, 1000 * mebibyte);
    device.uploadBytesPerFrame = uploads;

    for (int i = 0; i < 25; ++i)
    {
      device.load();
    }

    device.demandAll(allLevels);
    device.run(300);
    device.setBudget(squeezedBudget);
    device.run(60);

    const uint64_t lost = 25 * wholeBytes - (device.used() - 1000 * mebibyte);

    device.setBudget(4000 * mebibyte);

    // The rest of the dwell, and the uploads: 128 MiB are under way at once, for the 12 frames a texture takes to read
    // and upload, which here is less than the uploads allow
    const auto bound = static_cast<int>(vke::s_withheldDwellFrames + lost * 12 / (128 * mebibyte)) + 40;
    const int frames = device.runUntilMet(4000);

    check(frames <= bound, "after a second without memory all comes back in " + std::to_string(frames) + " of " +
                           std::to_string(bound) + " frames");
  }

  // At whatever budget: the levels withheld settle, however little is between two numbers of them
  void checkAnyBudget()
  {
    int restless = 0;

    for (uint64_t budget = 700; budget < 4000; budget += 61)
    {
      Device device(budget * mebibyte, 300 * mebibyte);
      device.loadScene(40);
      lookFrom(device, 100.0f, 12.0f);
      device.run(1000);
      device.resetCounts();
      device.run(600);
      restless += device.changes() > 0 ? 1 : 0;
    }

    check(restless == 0, "a scene at rest rests at any budget (" + std::to_string(restless) + " do not)");
  }

  // How often what is asked of the textures begins to grow or to fall
  class DemandTurns {
  public:
    explicit DemandTurns(const Device& device)
      : m_last(device.textures.size()), m_rising(device.textures.size())
    {
      follow(device);
      count = 0;
    }

    int count = 0;

    void follow(const Device& device)
    {
      for (size_t i = 0; i < m_last.size(); ++i)
      {
        const uint32_t demanded = device.textures[i].demanded;

        if (demanded != m_last[i])
        {
          const char rising = demanded > m_last[i] ? 1 : 0;

          count += rising != m_rising[i] ? 1 : 0;
          m_rising[i] = rising;
          m_last[i] = demanded;
        }
      }
    }

  private:
    std::vector<uint32_t> m_last;
    std::vector<char> m_rising;
  };

  // A camera that passes the textures: how often they turn from gaining to losing levels, or back, for each time what
  // is asked of them does
  void checkTurns(const uint64_t budget,
                  const int mostPercent)
  {
    constexpr int period = 4000;

    Device device(budget, 1000 * mebibyte);
    device.loadScene(100);
    lookFrom(device, 0.0f, 12.0f);
    device.run(600);
    device.resetCounts();

    DemandTurns demand(device);
    int turns = 0;

    device.run(2 * period, [&](const int frame) {
      const int phase = frame % period;

      lookFrom(device, 0.6f * static_cast<float>(std::min(phase, period - phase)), 12.0f);
      demand.follow(device);
    });

    for (const Device::Texture& texture : device.textures)
    {
      turns += texture.turns;
    }

    check(turns * 100 <= demand.count * mostPercent,
          "textures passed at " + std::to_string(budget / mebibyte) + " MiB turn " + std::to_string(turns) +
          " times, what is asked of them " + std::to_string(demand.count));
  }

  // The limit on a texture's levels says nothing of what it has now, which goes only later
  void checkCapUnderPressure()
  {
    constexpr uint32_t cap = 11;

    // Of 5100 MiB a little over half fits; with the cap all of it takes 320 MiB
    Device device(4000 * mebibyte, 1000 * mebibyte);
    device.loadScene(60);
    device.demandAll(allLevels);
    device.run(600);

    const uint32_t withheld = device.statistics.withheldLevels;
    device.capLevels(cap);
    const uint32_t least = leastResidentOver(device, 1000);

    check(withheld > 0, "a scene that does not fit goes without levels");
    check(least == cap, "a lower limit takes no more than it says (" + std::to_string(least) + ")");
    check(device.statistics.withheldLevels == 0, "and what fits with it is not withheld");

    device.capLevels(allLevels);
    device.run(1500);
    check(device.statistics.withheldLevels == withheld, "without the limit all is as it was");
    check(leastResident(device) >= allLevels - 2, "with as many levels");
    check(device.framesOverBudget == 0, "and never over the budget (" + std::to_string(device.framesOverBudget) + ")");
  }

  void checkCapDuringChanges()
  {
    Device device(4000 * mebibyte, 1000 * mebibyte);

    for (int i = 0; i < 25; ++i)
    {
      device.load(floorLevels);
    }

    device.demandAll(allLevels);

    // 7 frames are too few for a change, so each limit meets some under way
    device.run(400, [&](const int i) {
      if (i % 7 == 0)
      {
        device.capLevels(i % 3 == 0 ? 10 : i % 3 == 1 ? 12 : allLevels);
      }
    });

    device.capLevels(allLevels);
    device.runUntilMet(400);
    check(device.allMeetDemand(), "limits that change while textures do leave nothing behind");
    check(device.statistics.withheldLevels == 0, "nor anything withheld");
    check(device.framesOverBudget == 0, "within the budget all along");
  }

  // The old and the new image of a texture exist together while it changes, which is over soon and takes nothing from
  // others
  void checkGrowthBesideOld()
  {
    // 128 MiB at once, at a budget whose twentieth is less than their old images and what the new ones have so far
    Device device(3000 * mebibyte, 300 * mebibyte);

    for (int i = 0; i < 26; ++i)
    {
      device.textures[device.load(allLevels - 1)].demanded = allLevels;
    }

    uint32_t most = 0;
    int shrinks = 0;

    device.run(600, [&](int) { most = std::max(most, device.statistics.withheldLevels); });

    for (const Device::Texture& texture : device.textures)
    {
      shrinks += texture.shrinks;
    }

    check(device.allMeetDemand(), "textures that fit all grow");
    check(most == 0, "and their growing does not count as someone else's memory");
    check(shrinks == 0, "so none loses anything for it");
  }

  // One texture that is a third of the budget
  void checkLargeTexture()
  {
    Device device(260 * mebibyte, 60 * mebibyte);

    for (int i = 0; i < 10; ++i)
    {
      device.textures[device.load(11)].demanded = 10;
    }

    device.run(100);
    device.textures[device.load(12)].demanded = allLevels;
    device.run(400);

    check(device.textures.back().resident == allLevels, "a texture that fits only alone beside its old image grows");
    check(device.framesOverBudget == 0, "within the budget");
    check(std::ranges::all_of(device.textures, [](const auto& texture) { return texture.shrinks == 0; }),
          "at nobody's cost");
  }

  // What an application and a system may do in a frame
  void changeAnything(Device& device,
                      std::mt19937& random)
  {
    const auto below = [&](const uint32_t end) { return static_cast<uint32_t>(random() % end); };

    Device::Texture& texture = device.textures[below(40)];

    switch (below(200))
    {
      case 0: device.capLevels(9 + below(5)); break;
      case 1: device.setBudget((1000 + below(3000)) * mebibyte); break;
      case 2: texture = { .gone = true }; break;
      case 3: texture.refuses = below(2) == 0 ? Failure::memory : Failure::none; break;
      default: break;
    }

    texture.demanded = below(3) == 0 ? below(allLevels + 1) : texture.demanded;

    // Its place is another texture's as soon as the planner knows
    if (std::ranges::count(device.textures, false, &Device::Texture::gone) < 40)
    {
      device.load(floorLevels);
    }
  }

  // Space that is left over between textures costs them nothing until there is much of it
  void checkSpareMemory()
  {
    const auto residentAt = [](const uint64_t spare) {
      Device device(3000 * mebibyte, 500 * mebibyte);
      device.spare = spare;
      device.loadScene(60);
      device.demandAll(allLevels);
      device.run(1500);

      check(device.used() <= 3000 * mebibyte, "use is within the budget with " + std::to_string(spare / mebibyte) +
                                              " MiB to spare");

      return device.used() - 500 * mebibyte - spare;
    };

    const uint64_t resident = residentAt(0);

    check(residentAt(250 * mebibyte) == resident, "what is spare for textures is no one else's");
    check(residentAt(1000 * mebibyte) < resident, "but a lot of it counts");
  }

  // Anything in any order, then rest: errors in what the planner counts would add up and show
  void checkAnyOrder()
  {
    std::mt19937 random(11);
    Device device(3000 * mebibyte, 500 * mebibyte);

    device.loadScene(40);
    device.run(20000, [&](int) { changeAnything(device, random); });

    for (Device::Texture& texture : device.textures)
    {
      texture.refuses = Failure::none;
    }

    device.demandAll(allLevels);
    device.capLevels(allLevels);
    device.setBudget(8000 * mebibyte);
    device.run(5000);
    check(std::ranges::all_of(device.textures, [](const auto& t) { return t.gone || t.resident == allLevels; }),
          "after any changes there is room for all when there is");

    device.setBudget(2000 * mebibyte);
    device.run(1500);
    device.resetCounts();
    device.run(1000);
    check(device.used() <= 1800 * mebibyte && device.used() > 1300 * mebibyte,
          "and use stays where it should (" + std::to_string(device.used() / mebibyte) + " MiB)");
    check(device.changes() == 0, "without further changes");
  }

} // namespace

void checkPressureChanges()
{
  checkShortSqueeze(900 * mebibyte);
  checkShortSqueeze(2000 * mebibyte);
  checkAnyBudget();
  checkTurns(4000 * mebibyte, 100);
  checkTurns(3000 * mebibyte, 100);
  checkTurns(2200 * mebibyte, 100);
  // Where a texture has two levels fewer than it shows, single ones get what is left over, by turns
  checkTurns(1700 * mebibyte, 175);
  checkCapUnderPressure();
  checkCapDuringChanges();
  checkGrowthBesideOld();
  checkLargeTexture();
  checkSpareMemory();
  checkAnyOrder();
}
