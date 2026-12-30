#include "Check.h"
#include "components/assets/residency/ResidencyPlanner.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace {

  constexpr uint64_t mebibyte = 1024 * 1024;

  constexpr uint32_t allLevels = 13;
  constexpr uint32_t floorLevels = 7;
  constexpr uint64_t wholeBytes = 85 * mebibyte;

  using Failure = vke::ResidencySample::Failure;

  // Textures of 4096 x 4096 on a device that takes frames to change them, as TextureStreamer does, and more to free
  // what it replaced
  class Device final : public vke::ResidencyPlanner::Assets {
  public:
    struct Texture {
      uint32_t resident = allLevels;
      uint32_t demanded = 0;
      bool seen = true;
      bool gone = false;

      uint32_t target = allLevels;
      int framesLeft = 0;
      Failure failure = Failure::none;
      // How the next changes to more levels end
      Failure refuses = Failure::none;

      int refines = 0;
      int shrinks = 0;
      // Frames in which it had fewer levels than a view showed
      int shortFrames = 0;
      uint32_t worstShortfall = 0;
    };

    explicit Device(const uint64_t budget,
                    const uint64_t others = 0)
      : m_budget(budget),
        m_others(others)
    {
    }

    std::vector<Texture> textures;
    vke::ResidencyPlanner planner;
    vke::ResidencyStatistics statistics;
    int framesOverBudget = 0;

    uint32_t load(const uint32_t levels = allLevels)
    {
      const vke::ResidencySize size { .bytes = wholeBytes, .maxLevels = allLevels, .floorLevels = floorLevels };
      const uint32_t index = planner.add(size, levels);

      textures.resize(std::max<size_t>(textures.size(), index + 1));
      textures[index] = { .resident = levels, .target = levels };

      return index;
    }

    // Everything within the budget, coarser where the policy says so
    void loadScene(const uint32_t count)
    {
      for (uint32_t i = 0; i < count; ++i)
      {
        uint32_t levels = allLevels;

        while (levels > floorLevels && bytesOf(levels) > vke::residencyLoadBytes(used(), m_budget))
        {
          --levels;
        }

        load(levels);
      }
    }

    [[nodiscard]] static uint64_t bytesOf(const uint32_t levels)
    {
      return wholeBytes >> (2 * (allLevels - levels));
    }

    [[nodiscard]] uint64_t used() const
    {
      uint64_t bytes = m_others;

      for (const Texture& texture : textures)
      {
        bytes += texture.gone ? 0 : bytesOf(texture.resident);
        bytes += texture.framesLeft > 0 ? bytesOf(texture.target) : 0;
      }

      for (const Freed& freed : m_freed)
      {
        bytes += freed.bytes;
      }

      return bytes;
    }

    [[nodiscard]] vke::ResidencyPlanner::Memory memory() const
    {
      return { .usedBytes = m_measured, .budgetBytes = m_budget };
    }

    void setBudget(const uint64_t budget)
    {
      m_budget = budget;
    }

    void frame(const bool decide = true)
    {
      finishChanges();

      statistics = planner.update({ .usedBytes = m_measured, .budgetBytes = m_budget }, decide, *this);

      for (Texture& texture : textures)
      {
        const uint32_t shortfall = texture.demanded - std::min(texture.demanded, texture.resident);

        if (texture.seen && shortfall > 0)
        {
          ++texture.shortFrames;
          texture.worstShortfall = std::max(texture.worstShortfall, shortfall);
        }
      }

      m_measured = used();
      framesOverBudget += m_measured > m_budget ? 1 : 0;
    }

    void run(const int frames,
             const std::function<void(int)>& beforeFrame = {})
    {
      for (int i = 0; i < frames; ++i)
      {
        if (beforeFrame)
        {
          beforeFrame(i);
        }

        frame();
      }
    }

    [[nodiscard]] int changes() const
    {
      int count = 0;

      for (const Texture& texture : textures)
      {
        count += texture.refines + texture.shrinks;
      }

      return count;
    }

    void resetCounts()
    {
      framesOverBudget = 0;

      for (Texture& texture : textures)
      {
        texture.refines = 0;
        texture.shrinks = 0;
        texture.shortFrames = 0;
        texture.worstShortfall = 0;
      }
    }

    vke::ResidencySample sample(const uint32_t index) override
    {
      const Texture& texture = textures[index];

      return {
        .gone = texture.gone,
        .changing = texture.framesLeft > 0,
        .failure = texture.failure,
        .residentLevels = texture.resident,
        .demandedLevels = texture.demanded,
        .seen = texture.seen
      };
    }

    void change(const uint32_t index,
                const uint32_t levels) override
    {
      Texture& texture = textures[index];

      texture.failure = Failure::none;
      texture.target = levels;
      texture.framesLeft = levels == texture.resident ? 0 : levels < texture.resident ? 3 : 12;
      texture.refines += levels > texture.resident ? 1 : 0;
      texture.shrinks += levels < texture.resident ? 1 : 0;
    }

  private:
    struct Freed {
      uint64_t bytes = 0;
      int framesLeft = 0;
    };

    uint64_t m_budget;
    uint64_t m_others;
    // At the end of the last frame, as the engine measures it
    uint64_t m_measured = 0;
    std::vector<Freed> m_freed;

    void finishChanges()
    {
      std::erase_if(m_freed, [](Freed& freed) { return --freed.framesLeft <= 0; });

      for (Texture& texture : textures)
      {
        if (texture.framesLeft == 0 || --texture.framesLeft > 0)
        {
          continue;
        }

        if (texture.target > texture.resident && texture.refuses != Failure::none)
        {
          texture.failure = texture.refuses;
          continue;
        }

        m_freed.push_back({ .bytes = bytesOf(texture.resident), .framesLeft = 3 });
        texture.resident = texture.target;
      }
    }
  };

  // The level a texture at that distance shows, for one that shows all of its texels at 10
  uint32_t demandAt(const float distance)
  {
    const float level = std::max(std::log2(std::max(distance, 0.1f) / 10.0f), 0.0f);

    return allLevels - std::min(static_cast<uint32_t>(level), allLevels - 1);
  }

  // Textures in a row, the camera at a place along it
  void lookFrom(Device& device,
                const float camera,
                const float spacing)
  {
    for (size_t i = 0; i < device.textures.size(); ++i)
    {
      const float offset = static_cast<float>(i) * spacing - camera;

      device.textures[i].demanded = demandAt(std::abs(offset));
      device.textures[i].seen = offset > 0.0f;
    }
  }

  bool allMeetDemand(const Device& device)
  {
    return std::ranges::all_of(device.textures, [](const Device::Texture& texture) {
      return texture.resident >= texture.demanded;
    });
  }

  void checkComfortable()
  {
    Device device(8000 * mebibyte, 500 * mebibyte);
    device.loadScene(40);
    lookFrom(device, 0.0f, 30.0f);

    int looks = 0;

    device.run(1600, [&](int) { looks += device.planner.wantsDemand() ? 1 : 0; });

    check(device.changes() == 0, "with room nothing ever changes");
    check(looks <= 105, "and demand is asked for only now and then");
  }

  void checkPressure()
  {
    // 52 textures of 85 MiB and a gigabyte beside them do not fit; what is shown does
    Device device(4000 * mebibyte, 1000 * mebibyte);

    for (int i = 0; i < 52; ++i)
    {
      device.load();
    }

    lookFrom(device, 0.0f, 12.0f);

    int settled = 0;

    device.run(1000, [&](const int i) {
      settled = device.used() > 3600 * mebibyte ? i + 1 : settled;
    });

    check(settled < 60, "use falls below the high mark soon (frame " + std::to_string(settled) + ")");
    check(allMeetDemand(device), "and everything keeps what it shows");
    check(std::ranges::all_of(device.textures, [](const auto& texture) { return texture.shortFrames == 0; }),
          "in every frame");
    check(device.used() > 2500 * mebibyte, "no more is taken away than has to be");

    device.resetCounts();
    device.run(2000);
    check(device.changes() == 0, "then nothing changes any more");
  }

  void checkShortage()
  {
    // All of 60 textures at 85 MiB in view, and room for a sixth of them
    Device device(1000 * mebibyte);
    device.loadScene(60);

    for (Device::Texture& texture : device.textures)
    {
      texture.demanded = allLevels;
    }

    device.run(1500);
    device.resetCounts();
    device.run(1500);

    const auto [least, most] = std::ranges::minmax_element(device.textures, {}, &Device::Texture::resident);

    check(device.changes() == 0, "what does not fit settles too");
    check(most->resident - least->resident <= 1, "with the lack spread over all");
    check(least->resident == allLevels - 2 || least->resident == allLevels - 1,
          "and no more of it than there has to be");
    check(device.framesOverBudget == 0 && device.used() <= 900 * mebibyte, "within the budget");
    check(device.used() > 700 * mebibyte, "of which not much is left unused");
    check(device.statistics.belowDemand == 60 && device.statistics.withheldLevels >= 2, "and the statistics say so");
  }

  // Textures get what the rest leaves, also when that is above the low mark, once a peak has passed
  void checkSqueezed()
  {
    Device device(1000 * mebibyte, 810 * mebibyte);
    device.loadScene(20);

    for (Device::Texture& texture : device.textures)
    {
      texture.demanded = allLevels;
    }

    device.run(300);
    device.setBudget(850 * mebibyte);
    device.run(300);
    check(device.textures[0].resident == floorLevels, "without any room only the floor is left");

    device.setBudget(1000 * mebibyte);
    device.run(3000);
    device.resetCounts();
    device.run(1000);

    // 40 MiB for 20 textures: 1.3 MiB each
    check(std::ranges::all_of(device.textures, [](const auto& texture) { return texture.resident >= allLevels - 3; }),
          "a little room is used");
    check(device.changes() == 0 && device.used() <= 850 * mebibyte, "and no more");
  }

  void checkMotion()
  {
    Device device(4000 * mebibyte, 1000 * mebibyte);
    device.loadScene(100);
    lookFrom(device, 0.0f, 12.0f);
    device.run(600);
    device.resetCounts();

    // Along the row and back, twice, at a twentieth of the spacing a frame
    constexpr int period = 4000;

    const auto place = [](const int frame) {
      const int phase = frame % period;
      return 0.6f * static_cast<float>(phase < period / 2 ? phase : period - phase);
    };

    device.run(2 * period, [&](const int i) { lookFrom(device, place(i), 12.0f); });

    int mostChanges = 0;
    int shortFrames = 0;
    uint32_t worst = 0;

    for (const Device::Texture& texture : device.textures)
    {
      mostChanges = std::max(mostChanges, texture.refines + texture.shrinks);
      shortFrames += texture.shortFrames;
      worst = std::max(worst, texture.worstShortfall);
    }

    // Each pass takes it from the floor to all levels and back at most
    check(mostChanges <= 4 * 2 * 6, "a texture passed changes a level at a time (" + std::to_string(mostChanges) + ")");
    check(device.framesOverBudget == 0, "no frame is over the budget");
    check(worst <= 1, "none lacks more than a level (" + std::to_string(worst) + ")");
    check(shortFrames < 4000, "and seldom that (" + std::to_string(shortFrames) + " of 800000)");

    device.resetCounts();
    device.run(600);
    device.resetCounts();
    device.run(1000);
    check(device.changes() == 0, "and when the camera rests, so do they");
  }

  // Demand that jumps every few frames, as of something that blinks, must not be followed
  void checkOscillation()
  {
    Device device(4000 * mebibyte, 1000 * mebibyte);
    device.loadScene(60);

    const auto blink = [&](const int frame) {
      for (size_t i = 0; i < device.textures.size(); ++i)
      {
        device.textures[i].demanded = (static_cast<size_t>(frame) / 20 + i) % 2 == 0 ? 0 : 11;
      }
    };

    device.run(600, blink);
    device.resetCounts();
    device.run(2000, blink);

    check(device.changes() == 0, "what comes and goes within a second keeps its levels");
  }

  void checkDwell()
  {
    Device device(1000 * mebibyte);
    const uint32_t texture = device.load(floorLevels);
    device.textures[texture].demanded = allLevels;

    int ready = 0;

    while (device.textures[texture].resident < allLevels && ready < 200)
    {
      device.frame();
      ++ready;
    }

    check(device.textures[texture].resident == allLevels, "a texture gains what is drawn");

    // Longer than demand is held, and shorter than a texture keeps what it gained
    device.textures[texture].demanded = 0;
    device.setBudget(50 * mebibyte);
    device.run(static_cast<int>((vke::s_demandHoldFrames + vke::s_refinedDwellFrames) / 2));
    check(device.textures[texture].resident == allLevels, "it keeps levels it has just gained");

    device.run(static_cast<int>(vke::s_refinedDwellFrames));
    check(device.textures[texture].resident == floorLevels, "but not for ever");
  }

  void checkBytesUnderWay()
  {
    constexpr uint64_t limit = 128 * mebibyte;
    Device device(8000 * mebibyte);

    for (int i = 0; i < 40; ++i)
    {
      device.textures[device.load(floorLevels)].demanded = allLevels;
    }

    uint64_t most = 0;

    for (int i = 0; i < 600; ++i)
    {
      device.frame();

      uint64_t bytes = 0;

      for (const Device::Texture& texture : device.textures)
      {
        const bool growing = texture.framesLeft > 0 && texture.target > texture.resident;
        bytes += growing ? Device::bytesOf(texture.target) - Device::bytesOf(texture.resident) : 0;
      }

      most = std::max(most, bytes);
    }

    check(allMeetDemand(device), "many textures gain levels at once");
    check(most > 0 && most <= limit, "but never more bytes than are uploaded soon (" +
                                     std::to_string(most / mebibyte) + " MiB)");
  }

  void checkFailures()
  {
    Device device(4000 * mebibyte);

    const uint32_t refused = device.load(floorLevels);
    const uint32_t unreadable = device.load(floorLevels);

    device.textures[refused].demanded = allLevels;
    device.textures[refused].refuses = Failure::memory;
    device.textures[unreadable].demanded = allLevels;
    device.textures[unreadable].refuses = Failure::source;

    device.run(4000);

    const int tries = device.textures[refused].refines;
    check(tries >= 5 && tries <= 7, "without memory it asks again, ever later (" + std::to_string(tries) + " times)");
    check(device.textures[unreadable].refines == 1, "but not for a file that cannot be read");

    device.textures[refused].refuses = Failure::none;
    device.run(static_cast<int>(vke::s_longestRetryFrames) + 100);
    check(device.textures[refused].resident == allLevels, "and has its levels once there is memory");

    device.textures[unreadable].refuses = Failure::none;
    device.planner.requestLevels(unreadable, allLevels, device);
    device.run(30);
    check(device.textures[unreadable].resident == allLevels, "the application can still ask for the other");
  }

  void checkControl()
  {
    Device device(1500 * mebibyte);

    for (int i = 0; i < 20; ++i)
    {
      device.load();
    }

    device.planner.setControl(0, vke::ResidencyControl::pinned);
    device.planner.setControl(1, vke::ResidencyControl::application);
    device.planner.requestLevels(1, 9, device);
    device.run(600);

    check(device.textures[0].resident == allLevels && device.textures[2].resident < allLevels,
          "a pinned texture keeps levels that others lose");
    check(device.textures[1].resident == 9 && device.textures[1].shrinks == 1,
          "one the application set stays as it was set");

    device.textures[1].demanded = allLevels;
    device.run(300);
    check(device.textures[1].resident == 9, "whatever draws it");

    device.planner.setControl(1, vke::ResidencyControl::automatic);
    device.run(100);
    check(device.textures[1].resident == allLevels, "until it is given back");
  }

  void checkPreload()
  {
    Device device(1000 * mebibyte, 600 * mebibyte);

    const uint32_t texture = device.load(floorLevels);
    const uint32_t other = device.load(floorLevels);
    const uint32_t third = device.load(floorLevels);
    device.run(5);

    check(device.planner.preload(texture, allLevels, device.memory(), device), "what fits can be preloaded");
    check(device.planner.preload(texture, allLevels, device.memory(), device), "again too");
    check(device.planner.preload(other, allLevels, device.memory(), device), "and another beside it");
    check(!device.planner.preload(third, allLevels, device.memory(), device),
          "but not what no longer fits beside those on their way");
    check(device.planner.preload(third, 12, device.memory(), device), "though fewer levels may");

    device.run(200);
    check(device.textures[texture].resident == allLevels && device.textures[third].resident == 12, "it is all there");

    device.setBudget(900 * mebibyte);
    device.run(200);
    check(device.textures[texture].resident == allLevels, "and kept though nothing draws it");

    device.setBudget(750 * mebibyte);
    device.run(200);
    check(device.textures[texture].resident < allLevels, "unless it does not fit any more");
  }

  void checkRelease()
  {
    Device device(2000 * mebibyte);

    for (int i = 0; i < 30; ++i)
    {
      device.load();
      device.textures.back().demanded = 11;
    }

    // Some of them are changing by then
    device.run(6);

    for (size_t i = 0; i < 30; i += 2)
    {
      device.textures[i] = { .gone = true };
    }

    device.run(30);

    for (int i = 0; i < 15; ++i)
    {
      const uint32_t index = device.load();
      check(index < 30 && index % 2 == 0, "the place of a texture that is gone is used again");
      device.textures[index].demanded = 11;
    }

    device.run(600);
    check(device.planner.getItemCount() == 30 && allMeetDemand(device) && device.used() < 1800 * mebibyte,
          "and all goes on as before");
  }

  void checkPause()
  {
    Device device(1500 * mebibyte);

    for (int i = 0; i < 20; ++i)
    {
      device.load();
      device.textures.back().demanded = 11;
    }

    device.run(300);
    device.resetCounts();

    // A minimized window draws nothing, which says nothing of what is needed
    for (Device::Texture& texture : device.textures)
    {
      texture.demanded = 0;
    }

    for (int i = 0; i < 1000; ++i)
    {
      device.frame(false);
    }

    check(device.changes() == 0, "frames that show nothing change nothing");
  }

} // namespace

void checkPlanner()
{
  checkComfortable();
  checkPressure();
  checkShortage();
  checkSqueezed();
  checkMotion();
  checkOscillation();
  checkDwell();
  checkBytesUnderWay();
  checkFailures();
  checkControl();
  checkPreload();
  checkRelease();
  checkPause();
}
