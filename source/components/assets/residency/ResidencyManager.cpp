#include "ResidencyManager.h"
#include "components/assets/objects/Model.h"
#include "components/assets/objects/ModelStreamer.h"
#include "components/assets/textures/Texture2D.h"
#include "components/assets/textures/TextureStreamer.h"
#include "components/logicalDevice/LogicalDevice.h"
#include <algorithm>
#include <limits>
#include <utility>

namespace vke {

  namespace {

    // Giving memory back to the driver takes a while, so not in every frame that is short of it, and less often while
    // there is none to give
    constexpr uint32_t shortestTrimWait = 60;
    constexpr uint32_t longestTrimWait = 960;

    constexpr uint64_t unlimitedBytes = std::numeric_limits<uint64_t>::max();

  } // namespace

  ResidencyManager::ResidencyManager(LogicalDevice& logicalDevice,
                                     TextureStreamer& textureStreamer,
                                     ModelStreamer& modelStreamer,
                                     const vk::CommandPool commandPool,
                                     const ResidencySettings& settings)
    : m_logicalDevice(logicalDevice),
      m_textureStreamer(textureStreamer),
      m_modelStreamer(modelStreamer),
      m_commandPool(commandPool),
      m_settings(settings)
  {
  }

  ResidencyManager::~ResidencyManager()
  {
    for (const Asset& asset : m_assets)
    {
      if (const std::shared_ptr<Texture2D> texture = asset.texture.lock())
      {
        texture->getDemand().alertBelow = 0.0f;
      }

      if (const std::shared_ptr<Model> model = asset.model.lock())
      {
        model->getDemand().alertBelow = 0;
      }
    }
  }

  MipsNeeded ResidencyManager::neededForLoad(const uint32_t levels) const
  {
    return {
      .levels = levels,
      .maxExtent = m_settings.maxTextureDimension,
      .maxBytes = m_settings.enabled ? loadBytes() : unlimitedBytes
    };
  }

  ModelLevelsNeeded ResidencyManager::neededForModel(std::shared_ptr<DerivedDataCache> cache) const
  {
    return {
      .finest = m_settings.finestModelLod,
      .maxBytes = m_settings.enabled && m_modelLodsEnabled ? loadBytes() : unlimitedBytes,
      .cache = std::move(cache)
    };
  }

  uint64_t ResidencyManager::loadBytes() const
  {
    // What was loaded since the last frame counts too
    m_logicalDevice.updateMemoryUsage();

    const ResidencyPlanner::Memory memory = getMemory();

    return residencyLoadBytes(memory.usedBytes, memory.budgetBytes);
  }

  void ResidencyManager::add(const std::shared_ptr<Texture2D>& texture)
  {
    const uint32_t index = m_planner.add(sizeOf(*texture), texture->getResidentMipLevels());

    place(index, { .texture = texture });
    texture->m_residencyIndex = index;

    texture->getDemand().alertIndex = index;
    texture->getDemand().alerts = &m_planner.getAlerts();
    alertBeyond(m_planner.knownLevels(index), *texture);
  }

  void ResidencyManager::add(const std::shared_ptr<Model>& model)
  {
    if (model->getTriangleCount() < s_minModelLodTriangles)
    {
      return;
    }

    std::unique_ptr<uint64_t[]> bytes;
    const ResidencySize size = sizeOf(*model, bytes);
    const uint32_t index = m_planner.add(size, size.levels - model->getFinestResidentLevel());

    place(index, { .model = model, .modelBytes = std::move(bytes) });
    model->m_residencyIndex = index;

    model->getDemand().alertIndex = index;
    model->getDemand().alerts = &m_planner.getAlerts();
    alertBeyond(m_planner.knownLevels(index), *model);

    if (!model->m_levelsSettled)
    {
      m_pendingModels.push_back(index);
    }
  }

  void ResidencyManager::place(const uint32_t index,
                               Asset asset)
  {
    if (index == m_assets.size())
    {
      m_assets.emplace_back();
    }

    m_assets[index] = std::move(asset);
  }

  void ResidencyManager::takeModelLevels()
  {
    const size_t slice = std::clamp(m_pendingModels.size() / 16, s_fewestPending, s_mostPending);

    // Without them being made none come
    for (size_t i = 0; m_modelLodsEnabled && i < slice && !m_pendingModels.empty(); ++i)
    {
      m_nextPending = m_nextPending < m_pendingModels.size() ? m_nextPending : 0;

      if (awaitsLevels(m_pendingModels[m_nextPending]))
      {
        ++m_nextPending;
      }
      else
      {
        m_pendingModels[m_nextPending] = m_pendingModels.back();
        m_pendingModels.pop_back();
      }
    }
  }

  bool ResidencyManager::awaitsLevels(const uint32_t index)
  {
    Asset& asset = m_assets[index];
    const std::shared_ptr<Model> model = asset.model.lock();

    // Another asset may have the index by now
    if (!model || (model->m_levelsSettled && !model->hasLevels()))
    {
      return false;
    }

    if (!model->m_levelsSettled || model->getLodCount() == 0)
    {
      return true;
    }

    std::unique_ptr<uint64_t[]> bytes;
    const ResidencySize size = sizeOf(*model, bytes);

    m_planner.setSize(index, size, size.levels - model->getFinestResidentLevel());
    asset.modelBytes = std::move(bytes);
    alertBeyond(m_planner.knownLevels(index), *model);

    // What it holds may be more than the limit allows
    applyMaxLevels(index, size.maxLevels);

    return false;
  }

  void ResidencyManager::alertBeyond(const uint32_t known,
                                     Model& model)
  {
    // Demand is numbered from the finest level
    model.getDemand().alertBelow = model.getLodCount() + 1 - std::min(known, model.getLodCount() + 1);
  }

  void ResidencyManager::alertBeyond(const uint32_t known,
                                     Texture2D& texture)
  {
    const vk::Extent2D extent = texture.getExtent();

    texture.getDemand().alertBelow = coordsForMoreLevels(known, extent.width, extent.height, texture.getMipLevels());
  }

  void ResidencyManager::setEnabled(const bool enabled)
  {
    m_settings.enabled = enabled;
  }

  bool ResidencyManager::isEnabled() const
  {
    return m_settings.enabled;
  }

  void ResidencyManager::setMaxDimension(const uint32_t maxDimension)
  {
    m_settings.maxTextureDimension = maxDimension;

    for (uint32_t index = 0; index < m_assets.size(); ++index)
    {
      if (const std::shared_ptr<Texture2D> texture = m_assets[index].texture.lock())
      {
        applyMaxLevels(index, sizeOf(*texture).maxLevels);
      }
    }
  }

  uint32_t ResidencyManager::getMaxDimension() const
  {
    return m_settings.maxTextureDimension;
  }

  void ResidencyManager::setFinestModelLod(const uint32_t level)
  {
    m_settings.finestModelLod = level;

    applyModelLimits();
  }

  uint32_t ResidencyManager::getFinestModelLod() const
  {
    return m_settings.finestModelLod;
  }

  void ResidencyManager::setModelLodsEnabled(const bool enabled)
  {
    if (enabled != m_modelLodsEnabled)
    {
      m_modelLodsEnabled = enabled;

      applyModelLimits();
    }
  }

  void ResidencyManager::applyModelLimits()
  {
    for (uint32_t index = 0; index < m_assets.size(); ++index)
    {
      const std::shared_ptr<Model> model = m_assets[index].model.lock();

      // The others get theirs with their levels
      if (model && m_planner.getItem(index).size.levels > 1)
      {
        const uint32_t floorLevels = floorLevelsOf(*model);

        m_planner.setFloorLevels(index, floorLevels);
        applyMaxLevels(index, maxLevelsOf(model->getLodCount() + 1, floorLevels));
      }
    }
  }

  void ResidencyManager::applyMaxLevels(const uint32_t index,
                                        const uint32_t maxLevels)
  {
    const ResidencyPlanner::Item& item = m_planner.getItem(index);
    const uint32_t before = item.size.maxLevels;
    const uint32_t target = item.targetLevels;

    m_planner.setMaxLevels(index, maxLevels);

    // Without the manager nothing else gives an asset back what the last limit took
    const bool restores = !m_settings.enabled && target == before && item.control != ResidencyControl::application;

    if (target > maxLevels || (restores && target < maxLevels))
    {
      m_planner.requestLevels(index, maxLevels, *this);
    }
  }

  void ResidencyManager::setResidentLevels(const Texture2D& texture,
                                           const uint32_t levels)
  {
    const uint32_t index = texture.m_residencyIndex;
    const ResidencySize& size = m_planner.getItem(index).size;

    m_planner.setControl(index, ResidencyControl::application);
    m_planner.requestLevels(index, std::clamp<uint32_t>(levels, size.floorLevels, size.maxLevels), *this);
  }

  bool ResidencyManager::preload(const Texture2D& texture,
                                 const uint32_t levels)
  {
    m_logicalDevice.updateMemoryUsage();

    return m_planner.preload(texture.m_residencyIndex, levels, getMemory(), *this);
  }

  void ResidencyManager::pin(const Texture2D& texture)
  {
    m_planner.setControl(texture.m_residencyIndex, ResidencyControl::pinned);
  }

  void ResidencyManager::unpin(const Texture2D& texture)
  {
    m_planner.setControl(texture.m_residencyIndex, ResidencyControl::automatic);
  }

  TextureResidencyState ResidencyManager::getState(const Texture2D& texture) const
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

  bool ResidencyManager::preload(const Model& model,
                                 const uint32_t finest)
  {
    if (!model.m_residencyIndex)
    {
      return true;
    }

    m_logicalDevice.updateMemoryUsage();

    const uint32_t levels = m_planner.getItem(*model.m_residencyIndex).size.levels;

    return m_planner.preload(*model.m_residencyIndex, levels - std::min(finest, levels), getMemory(), *this);
  }

  void ResidencyManager::pin(const Model& model)
  {
    if (model.m_residencyIndex)
    {
      m_planner.setControl(*model.m_residencyIndex, ResidencyControl::pinned);
    }
  }

  void ResidencyManager::unpin(const Model& model)
  {
    if (model.m_residencyIndex)
    {
      m_planner.setControl(*model.m_residencyIndex, ResidencyControl::automatic);
    }
  }

  ModelResidencyState ResidencyManager::getState(const Model& model) const
  {
    ModelResidencyState state {
      .levelCount = model.getLodCount() + 1,
      .finestResidentLevel = model.getFinestResidentLevel(),
      .residentBytes = model.getResidentBytes()
    };

    if (model.m_residencyIndex)
    {
      const ResidencyPlanner::Item& item = m_planner.getItem(*model.m_residencyIndex);

      // The planner may learn of the levels a few frames later
      state.levelCount = item.size.levels;
      state.demandedLevel = item.size.levels - std::min(item.demand.levels, item.size.maxLevels);
      state.finestAllowedLevel = item.size.levels - item.size.maxLevels;
      state.control = item.control;
    }

    return state;
  }

  void ResidencyManager::noteCoarserObjects(const uint32_t count)
  {
    m_coarserObjects = count;
  }

  bool ResidencyManager::reclaim(const uint64_t bytes)
  {
    return m_settings.enabled && m_planner.reclaim(bytes, *this) > 0;
  }

  void ResidencyManager::relieve()
  {
    if (!m_settings.enabled || !m_logicalDevice.isBetweenFrames())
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

  bool ResidencyManager::beginDemand()
  {
    m_drawn = true;

    return m_settings.enabled && m_planner.wantsDemand();
  }

  void ResidencyManager::update()
  {
    takeModelLevels();

    const ResidencyPlanner::Memory memory = getMemory();

    if (m_settings.enabled)
    {
      trimMemory(memory);
    }

    m_statistics = m_planner.update(memory, m_settings.enabled && m_drawn, *this);
    m_statistics.coarserObjects = std::exchange(m_coarserObjects, 0);
    m_drawn = false;
  }

  void ResidencyManager::trimMemory(const ResidencyPlanner::Memory& memory)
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

  const ResidencyStatistics& ResidencyManager::getStatistics() const
  {
    return m_statistics;
  }

  ResidencyPlanner::Memory ResidencyManager::getMemory() const
  {
    return {
      .usedBytes = m_logicalDevice.getUsedMemory(),
      .budgetBytes = m_logicalDevice.getMemoryUsage().effectiveBudgetBytes,
      .spareBytes = m_logicalDevice.getMemoryUsage().textureSpareBytes
    };
  }

  ResidencySize ResidencyManager::sizeOf(const Texture2D& texture) const
  {
    const vk::Extent2D extent = texture.getExtent();
    const uint32_t most = neededMipLevels(extent.width, extent.height, { .maxExtent = m_settings.maxTextureDimension });

    return {
      .bytes = mipTailBytes(extent.width, extent.height, texture.getMipLevels()),
      .levels = static_cast<uint8_t>(texture.getMipLevels()),
      .maxLevels = static_cast<uint8_t>(most),
      .floorLevels = static_cast<uint8_t>(texture.getFloorMipLevels())
    };
  }

  ResidencySize ResidencyManager::sizeOf(const Model& model,
                                         std::unique_ptr<uint64_t[]>& bytes) const
  {
    const uint32_t levels = model.getLodCount() + 1;

    bytes = std::make_unique<uint64_t[]>(levels + 1);

    for (uint32_t count = 1; count <= levels; ++count)
    {
      bytes[count] = model.estimateBytes(levels - count);
    }

    const uint32_t floorLevels = floorLevelsOf(model);

    return {
      .bytes = bytes[levels],
      .levels = static_cast<uint8_t>(levels),
      .maxLevels = static_cast<uint8_t>(maxLevelsOf(levels, floorLevels)),
      .floorLevels = static_cast<uint8_t>(floorLevels),
      // A step takes about the same share of either, and a coarser shape shows more than a coarser texture
      .spared = 1,
      .bytesByLevels = bytes.get()
    };
  }

  uint32_t ResidencyManager::maxLevelsOf(const uint32_t levelCount,
                                         const uint32_t floorLevels) const
  {
    return std::max(levelCount - std::min(m_settings.finestModelLod, levelCount), floorLevels);
  }

  uint32_t ResidencyManager::floorLevelsOf(const Model& model) const
  {
    const uint32_t levels = model.getLodCount() + 1;

    if (!m_modelLodsEnabled || levels == 1)
    {
      return maxLevelsOf(levels, 1);
    }

    return levels - floorLevel(model.m_levels);
  }

  ResidencySample ResidencyManager::sample(const uint32_t index)
  {
    if (const std::shared_ptr<Texture2D> texture = m_assets[index].texture.lock())
    {
      return sampleTexture(index, *texture);
    }

    if (const std::shared_ptr<Model> model = m_assets[index].model.lock())
    {
      return sampleModel(index, *model);
    }

    return { .gone = true };
  }

  ResidencySample ResidencyManager::sampleTexture(const uint32_t index,
                                                  Texture2D& texture)
  {
    const ResidentMipsStatus status = texture.getResidentMipsStatus();
    const vk::Extent2D extent = texture.getExtent();
    const TextureDemand demand = texture.getDemand().take();
    const uint32_t demanded = demandedMipLevels(demand, extent.width, extent.height, texture.getMipLevels());

    alertBeyond(std::max(m_planner.knownLevels(index), demanded), texture);

    using Failure = ResidencySample::Failure;

    return {
      .changing = status == ResidentMipsStatus::changing,
      .failure = status == ResidentMipsStatus::outOfMemory ? Failure::memory
               : status == ResidentMipsStatus::sourceFailed ? Failure::source : Failure::none,
      .residentLevels = texture.getResidentMipLevels(),
      .changeBytes = texture.getChangeImageBytes(),
      .demandedLevels = demanded,
      .seen = demand.seen
    };
  }

  ResidencySample ResidencyManager::sampleModel(const uint32_t index,
                                                Model& model)
  {
    const ResidentLevelsStatus status = model.getResidentLevelsStatus();
    const uint32_t levels = m_planner.getItem(index).size.levels;
    const GeometryDemand demand = model.getDemand().take();
    const uint32_t demanded = demand.demandedLevels(levels);

    alertBeyond(std::max(m_planner.knownLevels(index), demanded), model);

    using Failure = ResidencySample::Failure;

    return {
      .changing = status == ResidentLevelsStatus::changing,
      .failure = status == ResidentLevelsStatus::outOfMemory ? Failure::memory
               : status == ResidentLevelsStatus::sourceFailed ? Failure::source : Failure::none,
      .residentLevels = levels - model.getFinestResidentLevel(),
      .changeBytes = model.getChangeBytes(),
      .demandedLevels = demanded,
      .seen = demand.seen
    };
  }

  void ResidencyManager::change(const uint32_t index,
                                const uint32_t levels)
  {
    if (const std::shared_ptr<Texture2D> texture = m_assets[index].texture.lock())
    {
      m_textureStreamer.setResidentMips(texture, levels);
    }
    else if (const std::shared_ptr<Model> model = m_assets[index].model.lock())
    {
      m_modelStreamer.setFinestLevel(model, m_planner.getItem(index).size.levels - levels);
    }
  }

  uint32_t ResidencyManager::changeNow(const uint32_t index,
                                       const uint32_t levels)
  {
    // What a released one held was retired with it
    uint32_t resident = levels;

    if (const std::shared_ptr<Texture2D> texture = m_assets[index].texture.lock())
    {
      m_textureStreamer.shrinkNow(texture, levels, m_commandPool);
      resident = texture->getResidentMipLevels();
    }
    else if (const std::shared_ptr<Model> model = m_assets[index].model.lock())
    {
      const uint32_t levelCount = m_planner.getItem(index).size.levels;

      m_modelStreamer.shrinkNow(model, levelCount - levels, m_commandPool);
      resident = levelCount - model->getFinestResidentLevel();
    }

    // Each before the next, which may need its memory
    m_logicalDevice.destroyRetiredBetweenFrames();

    return resident;
  }

} // namespace vke
