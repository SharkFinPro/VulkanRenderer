#include "Device.h"
#include <algorithm>
#include <cmath>
#include <cstddef>

Device::Device(const uint64_t budget,
               const uint64_t others)
  : m_budget(budget),
    m_others(others)
{
}

uint32_t Device::load(const uint32_t resident,
                      const uint32_t levels,
                      const uint8_t times)
{
  const vke::ResidencySize size {
    .bytes = bytesOf(levels),
    .levels = static_cast<uint8_t>(levels),
    .maxLevels = static_cast<uint8_t>(levels),
    .floorLevels = floorLevels
  };
  const uint32_t index = planner.add(size, resident, times);

  textures.resize(std::max<size_t>(textures.size(), index + 1));
  textures[index] = { .levels = levels, .resident = resident, .target = resident, .times = times };
  textures[index].alertAbove = planner.knownLevels(index);
  m_converts = m_converts || times > 1;
  m_measured = used();

  return index;
}

void Device::loadScene(const uint32_t count)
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

void Device::loadUnconverted(const uint32_t count,
                             const uint8_t times)
{
  for (uint32_t i = 0; i < count; ++i)
  {
    uint32_t levels = allLevels;

    while (levels > floorLevels && bytesOf(levels) * times > vke::residencyInterimBytes(used(), m_budget))
    {
      --levels;
    }

    load(levels, allLevels, times);
  }
}

int Device::unconverted() const
{
  return static_cast<int>(std::ranges::count_if(textures, [](const Texture& texture) {
    return !texture.gone && texture.times > 1;
  }));
}

void Device::convertAll()
{
  for (uint32_t i = 0; i < textures.size(); ++i)
  {
    if (!textures[i].gone && textures[i].times > 1)
    {
      planner.convert(i, *this);
    }
  }
}

void Device::capLevels(const uint32_t maxLevels)
{
  for (uint32_t i = 0; i < textures.size(); ++i)
  {
    const uint32_t most = std::min(maxLevels, textures[i].levels);

    planner.setMaxLevels(i, most);

    if (planner.getItem(i).targetLevels > most)
    {
      planner.requestLevels(i, most, *this);
    }
  }
}

uint64_t Device::bytesOf(const uint32_t levels)
{
  return wholeBytes >> (2 * (allLevels - levels));
}

uint64_t Device::bytesOf(const Texture& texture)
{
  return bytesOf(texture.resident) * texture.times;
}

uint64_t Device::targetBytes(const Texture& texture)
{
  return bytesOf(texture.target) * (texture.target < texture.resident ? texture.times : 1);
}

uint64_t Device::used() const
{
  uint64_t bytes = m_others + spare;

  for (const Texture& texture : textures)
  {
    bytes += texture.gone ? 0 : bytesOf(texture);
    bytes += texture.imageBytes;
  }

  for (const Freed& freed : m_freed)
  {
    bytes += freed.bytes;
  }

  return bytes;
}

vke::ResidencyPlanner::Memory Device::memory() const
{
  return { .usedBytes = m_measured, .budgetBytes = m_budget, .spareBytes = spare };
}

void Device::setBudget(const uint64_t budget)
{
  m_budget = budget;
}

void Device::frame(const bool decide)
{
  statistics = planner.update(memory(), decide, *this);

  if (m_converts)
  {
    convertAll();
  }

  advanceChanges();

  draw();

  m_measured = used();
  framesOverBudget += m_measured > m_budget ? 1 : 0;
}

void Device::draw()
{
  const bool wanted = planner.wantsDemand();

  for (uint32_t i = 0; i < textures.size(); ++i)
  {
    Texture& texture = textures[i];

    if (wanted && !texture.gone && texture.demanded > texture.alertAbove)
    {
      texture.alertAbove = allLevels;
      planner.getAlerts().add(i);
    }

    const uint32_t shortfall = texture.demanded - std::min(texture.demanded, texture.resident);

    if (texture.seen && shortfall > 0)
    {
      ++texture.shortFrames;
      texture.worstShortfall = std::max(texture.worstShortfall, shortfall);
    }
  }
}

void Device::run(const int frames,
                 const std::function<void(int)>& beforeFrame)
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

int Device::runUntilMet(const int most)
{
  int frames = 0;

  while (!allMeetDemand() && frames < most)
  {
    frame();
    ++frames;
  }

  return frames;
}

int Device::changes() const
{
  int count = 0;

  for (const Texture& texture : textures)
  {
    count += texture.refines + texture.shrinks;
  }

  return count;
}

void Device::resetCounts()
{
  framesOverBudget = 0;

  for (Texture& texture : textures)
  {
    texture.refines = 0;
    texture.shrinks = 0;
    texture.turns = 0;
    texture.shortFrames = 0;
    texture.worstShortfall = 0;
  }
}

bool Device::allMeetDemand() const
{
  return std::ranges::all_of(textures, [](const Texture& texture) {
    return texture.resident >= texture.demanded;
  });
}

void Device::demandAll(const uint32_t levels)
{
  for (Texture& texture : textures)
  {
    texture.demanded = levels;
  }
}

vke::ResidencySample Device::sample(const uint32_t index)
{
  Texture& texture = textures[index];

  texture.alertAbove = std::max(planner.knownLevels(index), texture.demanded);

  return {
    .gone = texture.gone,
    .changing = texture.framesLeft > 0,
    .failure = texture.failure,
    .residentLevels = texture.resident,
    .changeBytes = texture.imageBytes,
    .demandedLevels = texture.demanded,
    .seen = texture.seen,
    .residentTimes = texture.times
  };
}

void Device::change(const uint32_t index,
                    const uint32_t levels)
{
  Texture& texture = textures[index];
  const bool gains = levels > texture.resident;

  // A change that is dropped leaves its image behind for a while
  m_freed.push_back({ .bytes = texture.imageBytes, .framesLeft = 3 });

  texture.imageBytes = 0;
  texture.failure = Failure::none;
  texture.target = levels;
  texture.framesLeft = gains || (levels == texture.resident && texture.times > 1) ? 12
                     : levels == texture.resident ? 0 : 3;
  texture.uploadLeft = gains ? bytesOf(levels) - bytesOf(texture.resident) : 0;

  if (levels != texture.resident)
  {
    texture.turns += texture.refines + texture.shrinks > 0 && gains != texture.gained ? 1 : 0;
    texture.gained = gains;
    (gains ? texture.refines : texture.shrinks) += 1;
  }
}

void Device::upload()
{
  uint64_t left = uploadBytesPerFrame;

  for (Texture& texture : textures)
  {
    const uint64_t part = texture.framesLeft == 1 ? std::min(texture.uploadLeft, left) : 0;

    texture.uploadLeft -= part;
    left -= part;
  }
}

void Device::advanceChanges()
{
  std::erase_if(m_freed, [](Freed& freed) { return --freed.framesLeft <= 0; });

  if (uploadBytesPerFrame > 0)
  {
    upload();
  }

  makeImages();

  for (Texture& texture : textures)
  {
    const bool waiting = texture.target < texture.resident && texture.imageBytes == 0;
    const bool uploading = uploadBytesPerFrame > 0 && texture.framesLeft == 1 && texture.uploadLeft > 0;

    if (texture.framesLeft > 0 && !waiting && !uploading && --texture.framesLeft == 0)
    {
      finishChange(texture);
    }
  }
}

vke::ResidencyPlanner::ChangedNow Device::changeNow(const uint32_t index,
                                                    const uint32_t levels)
{
  Texture& texture = textures[index];

  texture.framesLeft = 0;
  texture.imageBytes = 0;
  texture.uploadLeft = 0;
  texture.resident = texture.fixed ? texture.resident : std::min(levels, texture.resident);
  texture.target = texture.resident;
  m_freed.clear();
  m_measured = used();

  return { .levels = texture.resident, .residentTimes = texture.times };
}

uint64_t Device::shrinkingBytes() const
{
  uint64_t bytes = 0;

  for (const Freed& freed : m_freed)
  {
    bytes += freed.replacedBy;
  }

  for (const Texture& texture : textures)
  {
    bytes += texture.target < texture.resident ? texture.imageBytes : 0;
  }

  return bytes;
}

void Device::makeImages()
{
  for (Texture& texture : textures)
  {
    if (texture.framesLeft == 0 || texture.imageBytes > 0)
    {
      continue;
    }

    const uint64_t bytes = targetBytes(texture);
    const uint64_t shrinking = shrinkingBytes();
    const bool ready = texture.target < texture.resident ? shrinking == 0 || shrinking + bytes <= 64 * mebibyte
                                                         : texture.framesLeft <= 9;

    texture.imageBytes = ready ? bytes : 0;
  }
}

void Device::finishChange(Texture& texture)
{
  const bool shrinks = texture.target < texture.resident;
  const bool tooLarge = texture.imageBytes > largestImage;
  const bool refused = !shrinks && (tooLarge || texture.refuses != Failure::none);

  m_freed.push_back({
    .bytes = refused ? texture.imageBytes : bytesOf(texture),
    .replacedBy = texture.target < texture.resident ? texture.imageBytes : 0,
    .framesLeft = 3
  });
  texture.imageBytes = 0;

  if (refused)
  {
    texture.failure = tooLarge ? Failure::memory : texture.refuses;
    return;
  }

  texture.resident = texture.target;
  texture.times = shrinks ? texture.times : uint8_t { 1 };
}

namespace {

  // The level a texture at that distance shows, for one that shows all of its texels at 10
  uint32_t demandAt(const float distance)
  {
    const float level = std::max(std::log2(std::max(distance, 0.1f) / 10.0f), 0.0f);

    return allLevels - std::min(static_cast<uint32_t>(level), allLevels - 1);
  }

} // namespace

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
