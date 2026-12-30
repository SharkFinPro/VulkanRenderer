#include "TextureResidencyManager.h"
#include "components/assets/textures/Texture2D.h"
#include "components/assets/textures/TextureStreamer.h"
#include "components/logicalDevice/LogicalDevice.h"
#include <algorithm>
#include <limits>

namespace vke {

  namespace {

    // Giving memory back to the driver takes a while, so not in every frame that is short of it, and less often while
    // there is none to give
    constexpr uint32_t shortestTrimWait = 60;
    constexpr uint32_t longestTrimWait = 960;

    constexpr uint64_t unlimitedBytes = std::numeric_limits<uint64_t>::max();

  } // namespace

  TextureResidencyManager::TextureResidencyManager(LogicalDevice& logicalDevice,
                                                   TextureStreamer& streamer,
                                                   const vk::CommandPool commandPool,
                                                   const bool enabled,
                                                   const uint32_t maxDimension)
    : m_logicalDevice(logicalDevice),
      m_streamer(streamer),
      m_commandPool(commandPool),
      m_enabled(enabled),
      m_maxDimension(maxDimension)
  {
  }

  TextureResidencyManager::~TextureResidencyManager()
  {
    for (const std::weak_ptr<Texture2D>& weak : m_textures)
    {
      if (const std::shared_ptr<Texture2D> texture = weak.lock())
      {
        texture->getDemand().alertBelow = 0.0f;
      }
    }
  }

  MipsNeeded TextureResidencyManager::neededForLoad(const uint32_t levels) const
  {
    uint64_t bytes = unlimitedBytes;

    if (m_enabled)
    {
      // What was loaded since the last frame counts too
      m_logicalDevice.updateMemoryUsage();

      const ResidencyPlanner::Memory memory = getMemory();

      bytes = residencyLoadBytes(memory.usedBytes, memory.budgetBytes);
    }

    return { .levels = levels, .maxExtent = m_maxDimension, .maxBytes = bytes };
  }

  void TextureResidencyManager::add(const std::shared_ptr<Texture2D>& texture)
  {
    const uint32_t index = m_planner.add(sizeOf(*texture), texture->getResidentMipLevels());

    if (index == m_textures.size())
    {
      m_textures.emplace_back();
    }

    m_textures[index] = texture;
    texture->m_residencyIndex = index;

    texture->getDemand().alertIndex = index;
    texture->getDemand().alerts = &m_planner.getAlerts();
    alertBeyond(m_planner.knownLevels(index), *texture);
  }

  void TextureResidencyManager::alertBeyond(const uint32_t known,
                                            Texture2D& texture)
  {
    const vk::Extent2D extent = texture.getExtent();

    texture.getDemand().alertBelow = coordsForMoreLevels(known, extent.width, extent.height, texture.getMipLevels());
  }

  void TextureResidencyManager::setEnabled(const bool enabled)
  {
    m_enabled = enabled;
  }

  bool TextureResidencyManager::isEnabled() const
  {
    return m_enabled;
  }

  void TextureResidencyManager::setMaxDimension(const uint32_t maxDimension)
  {
    m_maxDimension = maxDimension;

    for (uint32_t index = 0; index < m_textures.size(); ++index)
    {
      if (const std::shared_ptr<Texture2D> texture = m_textures[index].lock())
      {
        applyMaxDimension(index, *texture);
      }
    }
  }

  uint32_t TextureResidencyManager::getMaxDimension() const
  {
    return m_maxDimension;
  }

  void TextureResidencyManager::applyMaxDimension(const uint32_t index,
                                                  const Texture2D& texture)
  {
    const ResidencyPlanner::Item& item = m_planner.getItem(index);
    const uint32_t before = item.size.maxLevels;
    const uint32_t target = item.targetLevels;

    m_planner.setMaxLevels(index, sizeOf(texture).maxLevels);

    const uint32_t most = item.size.maxLevels;

    // Without the manager nothing else gives a texture back what the last limit took
    const bool restores = !m_enabled && target == before && item.control != ResidencyControl::application;

    if (target > most || (restores && target < most))
    {
      m_planner.requestLevels(index, most, *this);
    }
  }

  void TextureResidencyManager::setResidentLevels(const Texture2D& texture,
                                                  const uint32_t levels)
  {
    const uint32_t index = texture.m_residencyIndex;
    const ResidencySize& size = m_planner.getItem(index).size;

    m_planner.setControl(index, ResidencyControl::application);
    m_planner.requestLevels(index, std::clamp<uint32_t>(levels, size.floorLevels, size.maxLevels), *this);
  }

  bool TextureResidencyManager::preload(const Texture2D& texture,
                                        const uint32_t levels)
  {
    m_logicalDevice.updateMemoryUsage();

    return m_planner.preload(texture.m_residencyIndex, levels, getMemory(), *this);
  }

  void TextureResidencyManager::pin(const Texture2D& texture)
  {
    m_planner.setControl(texture.m_residencyIndex, ResidencyControl::pinned);
  }

  void TextureResidencyManager::unpin(const Texture2D& texture)
  {
    m_planner.setControl(texture.m_residencyIndex, ResidencyControl::automatic);
  }

  TextureResidencyState TextureResidencyManager::getState(const Texture2D& texture) const
  {
    const ResidencyPlanner::Item& item = m_planner.getItem(texture.m_residencyIndex);
    const vk::Extent2D extent = texture.getExtent();

    return {
      .residentLevels = texture.getResidentMipLevels(),
      .demandedLevels = std::min<uint32_t>(item.demand.levels, item.size.maxLevels),
      .maxLevels = item.size.maxLevels,
      .control = item.control,
      .residentBytes = mipTailBytes(extent.width, extent.height, texture.getResidentMipLevels())
    };
  }

  bool TextureResidencyManager::reclaim(const uint64_t bytes)
  {
    return m_enabled && m_planner.reclaim(bytes, *this) > 0;
  }

  void TextureResidencyManager::relieve()
  {
    if (!m_enabled || !m_logicalDevice.isBetweenFrames())
    {
      return;
    }

    m_logicalDevice.updateMemoryUsage();

    const ResidencyPlanner::Memory memory = getMemory();
    const ResidencyMarks marks = residencyMarks(memory.budgetBytes);

    const uint64_t used = residencyUsedBytes(memory.usedBytes, memory.spareBytes, memory.budgetBytes);

    if (used > marks.high && reclaim(used - marks.low))
    {
      m_logicalDevice.trimMemory();
      m_logicalDevice.updateMemoryUsage();
    }
  }

  bool TextureResidencyManager::beginDemand()
  {
    m_drawn = true;

    return m_enabled && m_planner.wantsDemand();
  }

  void TextureResidencyManager::update()
  {
    const ResidencyPlanner::Memory memory = getMemory();

    if (m_enabled)
    {
      trimMemory(memory);
    }

    m_statistics = m_planner.update(memory, m_enabled && m_drawn, *this);
    m_drawn = false;
  }

  void TextureResidencyManager::trimMemory(const ResidencyPlanner::Memory& memory)
  {
    if (m_trimFrames > 0)
    {
      --m_trimFrames;
    }
    // Blocks kept for the next allocations count as used, and would cost textures their levels
    else if (memory.usedBytes > residencyMarks(memory.budgetBytes).high)
    {
      m_trimWait = m_logicalDevice.trimMemory() > 0 ? shortestTrimWait
                                                    : std::clamp(m_trimWait * 2, shortestTrimWait, longestTrimWait);
      m_trimFrames = m_trimWait;
    }
  }

  const ResidencyStatistics& TextureResidencyManager::getStatistics() const
  {
    return m_statistics;
  }

  ResidencyPlanner::Memory TextureResidencyManager::getMemory() const
  {
    return {
      .usedBytes = m_logicalDevice.getUsedMemory(),
      .budgetBytes = m_logicalDevice.getMemoryUsage().effectiveBudgetBytes,
      .spareBytes = m_logicalDevice.getMemoryUsage().textureSpareBytes
    };
  }

  ResidencySize TextureResidencyManager::sizeOf(const Texture2D& texture) const
  {
    const vk::Extent2D extent = texture.getExtent();
    const uint32_t most = neededMipLevels(extent.width, extent.height, { .maxExtent = m_maxDimension });

    return {
      .bytes = mipTailBytes(extent.width, extent.height, texture.getMipLevels()),
      .levels = static_cast<uint8_t>(texture.getMipLevels()),
      .maxLevels = static_cast<uint8_t>(most),
      .floorLevels = static_cast<uint8_t>(texture.getFloorMipLevels())
    };
  }

  ResidencySample TextureResidencyManager::sample(const uint32_t index)
  {
    const std::shared_ptr<Texture2D> texture = m_textures[index].lock();

    if (!texture)
    {
      return { .gone = true };
    }

    const ResidentMipsStatus status = texture->getResidentMipsStatus();
    const vk::Extent2D extent = texture->getExtent();
    const TextureDemand demand = texture->getDemand().take();
    const uint32_t demanded = demandedMipLevels(demand, extent.width, extent.height, texture->getMipLevels());

    alertBeyond(std::max(m_planner.knownLevels(index), demanded), *texture);

    using Failure = ResidencySample::Failure;

    return {
      .changing = status == ResidentMipsStatus::changing,
      .failure = status == ResidentMipsStatus::outOfMemory ? Failure::memory
               : status == ResidentMipsStatus::sourceFailed ? Failure::source : Failure::none,
      .residentLevels = texture->getResidentMipLevels(),
      .changeBytes = texture->getChangeImageBytes(),
      .demandedLevels = demanded,
      .seen = demand.seen
    };
  }

  void TextureResidencyManager::change(const uint32_t index,
                                       const uint32_t levels)
  {
    if (const std::shared_ptr<Texture2D> texture = m_textures[index].lock())
    {
      m_streamer.setResidentMips(texture, levels);
    }
  }

  uint32_t TextureResidencyManager::changeNow(const uint32_t index,
                                              const uint32_t levels)
  {
    const std::shared_ptr<Texture2D> texture = m_textures[index].lock();

    // What it held was retired with it
    if (!texture)
    {
      return levels;
    }

    m_streamer.shrinkNow(texture, levels, m_commandPool);

    // Each before the next, which may need its memory
    m_logicalDevice.destroyRetiredBetweenFrames();

    return texture->getResidentMipLevels();
  }

} // namespace vke
