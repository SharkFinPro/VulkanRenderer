#include "Check.h"
#include "components/assets/residency/ResidencyPlanner.h"
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace {

  constexpr uint64_t s_mebibyte = 1024 * 1024;

  // Textures of 13 mip levels, which quarter, and models of 9 levels of detail, which halve
  constexpr uint32_t s_textureLevels = 13;
  constexpr uint32_t s_textureFloor = 7;
  constexpr uint32_t s_modelLevels = 9;
  constexpr uint32_t s_modelFloor = 3;
  constexpr uint64_t s_textureBytes = 85 * s_mebibyte;

  // Of a model with so many levels, by their number: the vertices of the finest and the triangles of all
  using ModelBytes = std::array<uint64_t, s_modelLevels + 1>;

  ModelBytes modelBytes()
  {
    ModelBytes bytes {};
    uint64_t indices = 0;

    for (uint32_t count = 1; count <= s_modelLevels; ++count)
    {
      const uint64_t vertices = 48 * s_mebibyte >> (s_modelLevels - count);

      indices += 12 * s_mebibyte >> (s_modelLevels - count);
      bytes[count] = vertices + indices;
    }

    return bytes;
  }

  // Assets of both kinds on a device that takes frames to change them and to free what they replaced
  class Device final : public vke::ResidencyPlanner::Assets {
  public:
    struct Asset {
      bool model = false;
      uint32_t resident = 0;
      uint32_t target = 0;
      uint32_t demanded = 0;
      bool seen = true;
      int framesLeft = 0;
      bool lost = false; // Its source cannot be read
      bool failed = false;
      int changes = 0;
      uint32_t fewest = 0;
    };

    vke::ResidencyPlanner planner;
    std::vector<Asset> assets;
    uint64_t budget = 0;
    uint64_t others = 0;
    int framesOverBudget = 0;

    explicit Device(const uint64_t budgetBytes)
      : budget(budgetBytes)
    {
    }

    uint32_t addTexture()
    {
      return add({ .bytes = s_textureBytes, .levels = s_textureLevels, .maxLevels = s_textureLevels,
                   .floorLevels = s_textureFloor }, false);
    }

    uint32_t addModel()
    {
      return add(modelSize(), true);
    }

    [[nodiscard]] vke::ResidencySize modelSize() const
    {
      return { .bytes = m_modelBytes[s_modelLevels], .levels = s_modelLevels, .maxLevels = s_modelLevels,
               .floorLevels = s_modelFloor, .spared = 1, .bytesByLevels = m_modelBytes.data() };
    }

    void addScene(const int count)
    {
      for (int i = 0; i < count; ++i)
      {
        addTexture();
        addModel();
      }
    }

    [[nodiscard]] uint64_t bytesOf(const Asset& asset,
                                   const uint32_t levels) const
    {
      return asset.model ? m_modelBytes[levels] : s_textureBytes >> (2 * (s_textureLevels - levels));
    }

    [[nodiscard]] uint64_t used() const
    {
      uint64_t bytes = others;

      for (const Asset& asset : assets)
      {
        bytes += bytesOf(asset, asset.resident);
        bytes += asset.framesLeft > 0 ? bytesOf(asset, asset.target) : 0;
      }

      for (const uint64_t freed : m_freed)
      {
        bytes += freed;
      }

      return bytes;
    }

    void run(const int frames)
    {
      for (int i = 0; i < frames; ++i)
      {
        frame();
      }
    }

    void frame()
    {
      planner.update({ .usedBytes = m_measured, .budgetBytes = budget }, true, *this);

      ++m_frame;
      m_freed[m_frame % m_freed.size()] = 0;

      for (Asset& asset : assets)
      {
        if (asset.framesLeft > 0 && --asset.framesLeft == 0)
        {
          asset.failed = asset.lost;
          m_freed[m_frame % m_freed.size()] += bytesOf(asset, asset.lost ? asset.target : asset.resident);
          asset.resident = asset.lost ? asset.resident : asset.target;
        }

        asset.fewest = std::min(asset.fewest, asset.resident);
      }

      m_measured = used();
      framesOverBudget += m_measured > budget ? 1 : 0;
    }

    void demandAll()
    {
      for (Asset& asset : assets)
      {
        asset.demanded = asset.model ? s_modelLevels : s_textureLevels;
      }
    }

    void resetCounts()
    {
      framesOverBudget = 0;

      for (Asset& asset : assets)
      {
        asset.changes = 0;
        asset.fewest = asset.resident;
      }
    }

    [[nodiscard]] int changes() const
    {
      int count = 0;

      for (const Asset& asset : assets)
      {
        count += asset.changes;
      }

      return count;
    }

    // The fewest and the most levels one of a kind has
    [[nodiscard]] std::pair<uint32_t, uint32_t> levelsOf(const bool models) const
    {
      std::pair<uint32_t, uint32_t> levels { UINT32_MAX, 0 };

      for (const Asset& asset : assets)
      {
        if (asset.model == models)
        {
          levels = { std::min(levels.first, asset.resident), std::max(levels.second, asset.resident) };
        }
      }

      return levels;
    }

    [[nodiscard]] bool allHave(const uint32_t textureLevels,
                               const uint32_t modelLevels) const
    {
      return std::ranges::all_of(assets, [&](const Asset& asset) {
        return asset.resident == (asset.model ? modelLevels : textureLevels);
      });
    }

    vke::ResidencySample sample(const uint32_t index) override
    {
      const Asset& asset = assets[index];

      return {
        .changing = asset.framesLeft > 0,
        .failure = asset.failed ? vke::ResidencySample::Failure::source : vke::ResidencySample::Failure::none,
        .residentLevels = asset.resident,
        .changeBytes = asset.framesLeft > 0 ? bytesOf(asset, asset.target) : 0,
        .demandedLevels = asset.demanded,
        .seen = asset.seen
      };
    }

    void change(const uint32_t index,
                const uint32_t levels) override
    {
      Asset& asset = assets[index];

      asset.target = levels;
      asset.failed = false;
      asset.framesLeft = levels == asset.resident ? 0 : 6;
      ++asset.changes;
    }

    vke::ResidencyPlanner::ChangedNow changeNow(const uint32_t index,
                                                const uint32_t levels) override
    {
      Asset& asset = assets[index];
      const bool fails = asset.lost && levels < asset.resident;

      asset.framesLeft = 0;
      asset.changes += fails ? 1 : 0;
      asset.resident = fails ? asset.resident : std::min(asset.resident, levels);
      m_measured = used();

      return { .levels = asset.resident, .lost = fails };
    }

  private:
    ModelBytes m_modelBytes = modelBytes();
    std::array<uint64_t, 4> m_freed {};
    size_t m_frame = 0;
    uint64_t m_measured = 0;

    uint32_t add(const vke::ResidencySize& size,
                 const bool model)
    {
      const uint32_t index = planner.add(size, size.levels);

      assets.resize(std::max<size_t>(assets.size(), index + 1));
      assets[index] = { .model = model, .resident = size.levels, .target = size.levels, .fewest = size.levels };
      m_measured = used();

      return index;
    }
  };

  void checkComfortable()
  {
    Device device(8000 * s_mebibyte);
    device.addScene(20);
    device.demandAll();
    device.run(1000);

    check(device.changes() == 0, "with room nothing changes");
  }

  // One budget for both, from a comfortable one to none and back
  void checkSqueeze()
  {
    Device device(4000 * s_mebibyte);
    device.addScene(20);
    device.demandAll();
    device.run(300);
    device.resetCounts();

    device.budget = 1500 * s_mebibyte;
    int settled = 0;

    for (int i = 0; i < 600; ++i)
    {
      device.frame();
      settled = device.used() > device.budget / 10 * 9 ? i + 1 : settled;
    }

    check(settled < 60, "a squeezed scene is within its budget soon (frame " + std::to_string(settled) + ")");

    const auto [fewestTexture, mostTexture] = device.levelsOf(false);
    const auto [fewestModel, mostModel] = device.levelsOf(true);

    check(mostTexture - fewestTexture <= 1, "the textures share the lack");
    check(mostModel - fewestModel <= 1, "and so do the models");
    check(s_modelLevels - fewestModel < s_textureLevels - fewestTexture, "which lack one level less");

    device.resetCounts();
    device.run(1500);
    check(device.changes() == 0, "then nothing changes any more");
    check(device.framesOverBudget == 0, "nor passes the budget");

    device.budget = 4000 * s_mebibyte;
    int frames = 0;

    while (!device.allHave(s_textureLevels, s_modelLevels) && frames < 2000)
    {
      device.frame();
      ++frames;
    }

    check(frames < 700, "all comes back once there is room (" + std::to_string(frames) + " frames)");
    device.resetCounts();
    device.run(1000);
    check(device.changes() == 0, "and stays");
  }

  void checkFloors()
  {
    Device device(4000 * s_mebibyte);
    device.addScene(20);
    device.demandAll();
    device.run(100);
    device.budget = 10 * s_mebibyte;
    device.run(1000);

    check(device.allHave(s_textureFloor, s_modelFloor), "without any room the floors are left");
    check(std::ranges::all_of(device.assets, [](const Device::Asset& asset) {
      return asset.fewest >= (asset.model ? s_modelFloor : s_textureFloor);
    }), "and none ever had less");

    device.planner.reclaim(1000 * s_mebibyte, device);
    check(device.allHave(s_textureFloor, s_modelFloor), "nor when memory is wanted at once");
  }

  // What no view shows gives way first, which nothing is while rays may meet all
  void checkTraced()
  {
    Device device(3000 * s_mebibyte);
    device.addScene(20);
    device.demandAll();

    for (size_t i = 0; i < 20; ++i)
    {
      device.assets[i].seen = false;
    }

    device.run(1500);
    const uint32_t hidden = device.assets[1].resident;
    const uint32_t shown = device.assets[21].resident;
    check(hidden < shown, "a model behind the camera has fewer levels than one before it");

    for (Device::Asset& asset : device.assets)
    {
      asset.seen = true;
    }

    device.run(1500);
    check(device.assets[1].resident == device.assets[21].resident, "but as many where rays may meet it");
  }

  void checkAdoption()
  {
    Device device(4000 * s_mebibyte);
    const uint32_t model = device.addModel();
    const std::array<uint64_t, 2> bytes { 0, modelBytes()[s_modelLevels] };

    // As it was before its coarser levels were made
    check(device.planner.setSize(model, { .bytes = bytes[1], .levels = 1, .maxLevels = 1, .floorLevels = 1,
                                          .bytesByLevels = bytes.data() }, 1), "a model has no levels at first");
    check(device.planner.setSize(model, device.modelSize(), s_modelLevels), "and gets them later");
    device.assets[model].demanded = 5;

    const auto& item = device.planner.getItem(model);
    check(item.residentLevels == s_modelLevels && item.targetLevels == s_modelLevels, "all of which it holds then");

    device.budget = 60 * s_mebibyte;
    device.run(400);
    check(device.assets[model].resident == 5 || device.assets[model].resident == 6,
          "and gives up what it does not show then");

    device.budget = 4000 * s_mebibyte;
    device.planner.setMaxLevels(model, 4);
    device.planner.requestLevels(model, 4, device);
    device.run(400);
    check(device.assets[model].resident == 4, "a limit takes even what is shown");

    device.planner.setMaxLevels(model, s_modelLevels);
    device.run(400);
    check(device.assets[model].resident >= 5, "which comes back without it");
  }

  void checkPreloaded()
  {
    Device device(4000 * s_mebibyte);
    const uint32_t model = device.addModel();
    const std::array<uint64_t, 2> bytes { 0, modelBytes()[s_modelLevels] };

    check(device.planner.setSize(model, { .bytes = bytes[1], .levels = 1, .maxLevels = 1, .floorLevels = 1,
                                          .bytesByLevels = bytes.data() }, 1), "another has none either");
    check(device.planner.preload(model, 1, { .usedBytes = 0, .budgetBytes = device.budget }, device),
          "a model can be preloaded before it has levels");
    check(device.planner.setSize(model, device.modelSize(), s_modelLevels), "and gets them");

    // Room for it, but not without something to take levels from
    device.budget = 80 * s_mebibyte;
    device.run(200);
    check(device.assets[model].resident >= s_modelLevels - 1, "and then all of them count as drawn");
  }

  // A model whose file is gone cannot even lose levels, and must not try in every frame
  void checkLost()
  {
    Device device(1000 * s_mebibyte);

    for (int i = 0; i < 20; ++i)
    {
      device.addModel();
    }

    device.demandAll();
    device.assets[3].lost = true;
    device.run(300);
    device.budget = 500 * s_mebibyte;
    device.resetCounts();
    device.run(1200);

    check(device.assets[3].resident == s_modelLevels, "a lost model keeps what it has");
    check(device.assets[3].changes <= 3, "and is asked seldom (" + std::to_string(device.assets[3].changes) + ")");
    check(device.used() <= device.budget, "while the others make the room");
  }

  // Half of the models, so that the others have to make up for what those cannot give
  void checkManyLost()
  {
    Device device(8000 * s_mebibyte);

    for (int i = 0; i < 20; ++i)
    {
      device.addModel();
      device.assets.back().lost = i < 10;
    }

    device.demandAll();
    device.run(300);
    device.budget = 1000 * s_mebibyte;
    device.run(600);
    device.resetCounts();
    device.run(3000);

    check(device.used() <= vke::residencyMarks(device.budget).high,
          "with half of the models lost use stays below the mark (" + std::to_string(device.used() * 100 / device.budget) +
          "%)");
    check(device.framesOverBudget == 0, "in every frame");
  }

  // The first ones asked cannot give anything, which is known only once they were
  void checkLostReclaim()
  {
    Device device(8000 * s_mebibyte);

    for (int i = 0; i < 20; ++i)
    {
      device.addModel();
      device.assets.back().lost = i < 10;
    }

    const uint64_t freed = device.planner.reclaim(600 * s_mebibyte, device);
    check(freed >= 600 * s_mebibyte, "with half of the models lost the others free what is wanted at once (" +
                                     std::to_string(freed / s_mebibyte) + " MiB)");

    for (int i = 0; i < 10; ++i)
    {
      device.planner.reclaim(1000 * s_mebibyte, device);
    }

    check(std::ranges::all_of(device.assets, [](const Device::Asset& asset) {
      return asset.lost ? asset.changes == 1 : asset.resident == s_modelFloor;
    }), "and each lost one was asked once");
  }

  // Its levels become known, or it is taken for another, while it changes. What is counted of the change must go again
  // with it: here so often that anything left would fill the budget.
  void checkResizedDuringChange()
  {
    Device device(4000 * s_mebibyte);
    device.addModel();
    device.demandAll();
    int refused = 0;

    for (int round = 0; round < 20; ++round)
    {
      device.budget = 40 * s_mebibyte;
      device.run(600);
      device.budget = 400 * s_mebibyte;

      for (int i = 0; i < 600 && device.assets[0].framesLeft == 0; ++i)
      {
        device.frame();
      }

      refused += device.planner.setSize(0, device.modelSize(), device.assets[0].resident) ? 0 : 1;
    }

    check(refused == 20, "a size is not taken during a change");
    device.run(5000);
    check(device.assets[0].resident == s_modelLevels, "and what is counted of changes is right after them");
  }

} // namespace

void checkPolicy()
{
  checkComfortable();
  checkSqueeze();
  checkFloors();
  checkTraced();
  checkAdoption();
  checkPreloaded();
  checkLost();
  checkManyLost();
  checkLostReclaim();
  checkResizedDuringChange();
}
