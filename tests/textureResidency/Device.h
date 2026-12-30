#ifndef VKE_TESTS_TEXTURERESIDENCY_DEVICE_H
#define VKE_TESTS_TEXTURERESIDENCY_DEVICE_H

#include "components/assets/residency/ResidencyPlanner.h"
#include <cstddef>
#include <cstdint>
#include <functional>
#include <vector>

constexpr uint64_t mebibyte = 1024 * 1024;

// Of a texture of 4096 x 4096
constexpr uint32_t allLevels = 13;
constexpr uint32_t floorLevels = 7;
constexpr uint64_t wholeBytes = 85 * mebibyte;

using Failure = vke::ResidencySample::Failure;

// Textures on a device that takes frames to change them, as TextureStreamer does, and more to free what it replaced
class Device final : public vke::ResidencyPlanner::Assets {
public:
  struct Texture {
    // 4096 x 4096 for all, or as many levels fewer
    uint32_t levels = allLevels;
    uint32_t resident = allLevels;
    uint32_t demanded = 0;
    // The planner is told once when a draw asks for more
    uint32_t alertAbove = allLevels;
    bool seen = true;
    bool gone = false;

    uint32_t target = allLevels;
    int framesLeft = 0;
    // Of the levels to gain that are still to be uploaded, for a device with an upload budget
    uint64_t uploadLeft = 0;
    // Of the image for the change under way, once there is one
    uint64_t imageBytes = 0;
    Failure failure = Failure::none;
    // It cannot lose levels at once
    bool fixed = false;
    // What it takes is so many times as much until it is converted, by a change that does not take levels away
    uint8_t times = 1;
    // How the next changes to more levels end
    Failure refuses = Failure::none;

    int refines = 0;
    int shrinks = 0;
    // Changes the other way than the one before
    int turns = 0;
    bool gained = false;
    // Frames in which it had fewer levels than a view showed
    int shortFrames = 0;
    uint32_t worstShortfall = 0;
  };

  explicit Device(uint64_t budget,
                  uint64_t others = 0);

  std::vector<Texture> textures;
  vke::ResidencyPlanner planner;
  vke::ResidencyStatistics statistics;
  int framesOverBudget = 0;
  // Free in the blocks the textures share, and in use for the driver
  uint64_t spare = 0;
  // With 0 a texture gains levels in a fixed number of frames, however many others do
  uint64_t uploadBytesPerFrame = 0;
  // Changes that need a larger image find no memory for it
  uint64_t largestImage = UINT64_MAX;

  uint32_t load(uint32_t resident = allLevels,
                uint32_t levels = allLevels,
                uint8_t times = 1);

  // Everything within the budget, coarser where the policy says so
  void loadScene(uint32_t count);

  // The same for textures that take so many times as much until they are converted
  void loadUnconverted(uint32_t count,
                       uint8_t times);

  // How many are still to be converted
  [[nodiscard]] int unconverted() const;

  // What ResidencyManager does for them after each update
  void convertAll();

  // What AssetManager::setMaxTextureDimension does
  void capLevels(uint32_t maxLevels);

  [[nodiscard]] static uint64_t bytesOf(uint32_t levels);

  [[nodiscard]] static uint64_t bytesOf(const Texture& texture);

  [[nodiscard]] uint64_t used() const;

  [[nodiscard]] vke::ResidencyPlanner::Memory memory() const;

  void setBudget(uint64_t budget);

  void frame(bool decide = true);

  void run(int frames,
           const std::function<void(int)>& beforeFrame = {});

  // Runs until all have what they show, and returns the frames that took, or most
  int runUntilMet(int most);

  [[nodiscard]] int changes() const;

  void resetCounts();

  [[nodiscard]] bool allMeetDemand() const;

  // Asks all for the same number of levels
  void demandAll(uint32_t levels);

  vke::ResidencySample sample(uint32_t index) override;

  void change(uint32_t index,
              uint32_t levels) override;

  vke::ResidencyPlanner::ChangedNow changeNow(uint32_t index,
                                              uint32_t levels) override;

private:
  struct Freed {
    uint64_t bytes = 0;
    // What is there in its place, for one that lost levels
    uint64_t replacedBy = 0;
    int framesLeft = 0;
  };

  uint64_t m_budget;
  uint64_t m_others;
  // At the end of the last frame, as the engine measures it
  uint64_t m_measured = 0;
  std::vector<Freed> m_freed;
  bool m_converts = false;

  // What TextureStreamer does in a frame, after the planner
  void advanceChanges();

  // What the renderer does after that
  void draw();

  void finishChange(Texture& texture);

  // Of the image that takes the texture's place
  [[nodiscard]] static uint64_t targetBytes(const Texture& texture);

  // The new images of changes: of one that gains levels once its file is read, and of those that lose some as many at
  // once as TextureStreamer allows
  void makeImages();

  // Of the images of those that lose levels, until what they replace is gone
  [[nodiscard]] uint64_t shrinkingBytes() const;

  // Shares a frame's uploads out in the order of the textures
  void upload();
};

// Textures in a row, the camera at a place along it. Each shows all of its texels at a distance of 10.
void lookFrom(Device& device,
              float camera,
              float spacing);

#endif //VKE_TESTS_TEXTURERESIDENCY_DEVICE_H
