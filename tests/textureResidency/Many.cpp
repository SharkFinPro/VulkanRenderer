#include "Check.h"
#include "Device.h"
#include <algorithm>
#include <cstdint>
#include <string>

namespace {

  // Of a texture of 1024 x 1024
  constexpr uint32_t smallLevels = 11;
  constexpr uint32_t count = 2000;

  // With memory for all of them, beside what they replace
  constexpr uint64_t largeBudget = 24000 * mebibyte;

  // The texture is drawn closer from one frame to the next: the frames until it is asked to gain levels
  int framesToRequest(Device& device,
                      const uint32_t index,
                      const uint32_t levels)
  {
    device.textures[index].demanded = levels;

    int frames = 0;

    while (device.textures[index].target < levels && frames < 200)
    {
      device.frame();
      ++frames;
    }

    return frames;
  }

  void checkLatency()
  {
    Device device(largeBudget);

    for (uint32_t i = 0; i < count; ++i)
    {
      device.load(9, smallLevels);
    }

    // They have the level ahead of what they show, so nothing is to be done
    device.demandAll(8);
    device.run(500);
    check(device.changes() == 0, "many textures with what they need stay as they are");

    int most = 0;

    for (uint32_t index = 5; index < count; index += 97)
    {
      most = std::max(most, framesToRequest(device, index, 10));
    }

    check(most <= 2, "one that needs more asks for it at once (" + std::to_string(most) + " frames)");

    // As when the camera jumps
    for (uint32_t i = 0; i < 200; ++i)
    {
      device.textures[i * 9].demanded = 10;
    }

    device.uploadBytesPerFrame = 16 * mebibyte;

    // 200 textures times 4 MiB
    const int frames = device.runUntilMet(1000);
    check(frames <= 120, "hundreds are there about as soon as they can be uploaded (" + std::to_string(frames) +
                         " frames)");
  }

  void checkManyAtFloor()
  {
    constexpr uint64_t uploads = 16 * mebibyte;

    Device device(largeBudget);
    device.uploadBytesPerFrame = uploads;

    for (uint32_t i = 0; i < count; ++i)
    {
      device.load(floorLevels, smallLevels);
    }

    device.demandAll(smallLevels);

    const int needed = static_cast<int>(count * Device::bytesOf(smallLevels) / uploads);
    const int frames = device.runUntilMet(8000);

    check(frames <= needed * 5 / 4, "thousands gain their levels as fast as they can be uploaded (" +
                                    std::to_string(frames) + " frames, " + std::to_string(needed) + " of uploads)");
    device.run(100);
    device.resetCounts();
    device.run(200);
    check(device.changes() == 0, "and rest then");
  }

  void checkManyShort()
  {
    Device device(3000 * mebibyte, 500 * mebibyte);

    for (uint32_t i = 0; i < count; ++i)
    {
      device.load(floorLevels, smallLevels);
    }

    device.demandAll(smallLevels);
    device.run(1500);
    device.resetCounts();
    device.run(500);
    check(device.changes() == 0, "without memory for thousands they settle too");
    check(device.used() > 2300 * mebibyte && device.used() <= 2700 * mebibyte, "with most of it in use");
  }

} // namespace

void checkManyTextures()
{
  checkLatency();
  checkManyAtFloor();
  checkManyShort();
}
