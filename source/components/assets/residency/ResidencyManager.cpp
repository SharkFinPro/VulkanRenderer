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
      if (const std::shared_ptr<Texture2D> texture = lockTexture(asset))
      {
        texture->getDemand().alertBelow = 0.0f;
      }

      if (const std::shared_ptr<Model> model = lockModel(asset))
      {
        model->getDemand().alertBelow = 0;
      }
    }
  }

  MipsNeeded ResidencyManager::neededForLoad(const uint32_t levels) const
  {
    MipsNeeded needed { .levels = levels, .maxExtent = m_settings.maxTextureDimension };

    if (m_settings.enabled)
    {
      const ResidencyPlanner::Memory memory = getMemoryNow();

      needed.maxBytes = residencyLoadBytes(memory.usedBytes, memory.budgetBytes);
      needed.maxInterimBytes = residencyInterimBytes(memory.usedBytes, memory.budgetBytes);
    }

    return needed;
  }

  ModelLevelsNeeded ResidencyManager::neededForModel(std::shared_ptr<DerivedDataCache> cache) const
  {
    ModelLevelsNeeded needed {
      .finest = m_settings.finestModelLod,
      .cache = std::move(cache),
      .keepsGeometry = m_settings.keepModelGeometry
    };

    if (m_settings.enabled && m_modelLodsEnabled)
    {
      const ResidencyPlanner::Memory memory = getMemoryNow();

      needed.maxBytes = residencyLoadBytes(memory.usedBytes, memory.budgetBytes);
      needed.maxPeakBytes = memory.budgetBytes - std::min(memory.usedBytes, memory.budgetBytes);
    }

    return needed;
  }

  ResidencyPlanner::Memory ResidencyManager::getMemoryNow() const
  {
    m_logicalDevice.updateMemoryUsage();

    return getMemory();
  }

  std::shared_ptr<Texture2D> ResidencyManager::lockTexture(const Asset& asset)
  {
    std::shared_ptr<const void> owner = asset.texture != nullptr ? asset.owner.lock() : nullptr;

    return owner ? std::shared_ptr<Texture2D>(std::move(owner), asset.texture) : nullptr;
  }

  std::shared_ptr<Model> ResidencyManager::lockModel(const Asset& asset)
  {
    std::shared_ptr<const void> owner = asset.model != nullptr ? asset.owner.lock() : nullptr;

    return owner ? std::shared_ptr<Model>(std::move(owner), asset.model) : nullptr;
  }

  void ResidencyManager::add(const std::shared_ptr<Texture2D>& texture)
  {
    const uint32_t index = m_planner.add(sizeOf(*texture), texture->getResidentMipLevels(),
                                         residentTimesOf(*texture));

    place(index, { .texture = texture.get(), .owner = texture });
    texture->m_residencyIndex = index;

    texture->getDemand().alertIndex = index;
    texture->getDemand().alerts = &m_planner.getAlerts();
    alertBeyond(m_planner.knownLevels(index), *texture);

    if (texture->awaitsCompression())
    {
      m_pendingTextures.add(texture);
    }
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

    place(index, { .model = model.get(), .owner = model, .modelBytes = std::move(bytes) });
    model->m_residencyIndex = index;

    model->getDemand().alertIndex = index;
    model->getDemand().alerts = &m_planner.getAlerts();
    alertBeyond(m_planner.knownLevels(index), size.levels, *model);

    if (!model->m_levelsSettled)
    {
      m_pendingModels.add(model);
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

  bool ResidencyManager::awaitsLevels(const Model& model)
  {
    if (model.m_levelsSettled && !model.hasLevels())
    {
      return false;
    }

    // While objects are drawn whole nothing is to be taken from them, and no levels are made
    if (!m_modelLodsEnabled || !model.m_levelsSettled || model.getLodCount() == 0)
    {
      return true;
    }

    const uint32_t index = *model.m_residencyIndex;

    std::unique_ptr<uint64_t[]> bytes;
    const ResidencySize size = sizeOf(model, bytes);

    if (!m_planner.setSize(index, size, size.levels - model.getFinestResidentLevel()))
    {
      return true;
    }

    Asset& asset = m_assets[index];
    asset.modelBytes = std::move(bytes);
    alertBeyond(m_planner.knownLevels(index), size.levels, *asset.model);

    // What it holds may be more than the limit allows
    applyMaxLevels(index, size.maxLevels);

    return false;
  }

  void ResidencyManager::alertBeyond(const uint32_t known,
                                     const uint32_t levelCount,
                                     Model& model)
  {
    // Demand is numbered from the finest level
    model.getDemand().alertBelow = levelCount - std::min(known, levelCount);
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
      if (const std::shared_ptr<Texture2D> texture = lockTexture(m_assets[index]))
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
      const std::shared_ptr<Model> model = lockModel(m_assets[index]);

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

    return {
      .residentLevels = texture.getResidentMipLevels(),
      .demandedLevels = std::min<uint32_t>(item.demand.levels, item.size.maxLevels),
      .maxLevels = item.size.maxLevels,
      .control = item.control,
      .residentBytes = texture.getResidentBytes(),
      .compressed = texture.isCompressed()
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
    m_pendingModels.look([this](const Model& model) { return awaitsLevels(model); });

    const ResidencyPlanner::Memory memory = getMemory();

    if (m_settings.enabled)
    {
      trimMemory(memory);
    }

    m_statistics = m_planner.update(memory, m_settings.enabled && m_drawn, *this);

    // After those that lack levels, which get theirs compressed
    m_pendingTextures.look([this](const Texture2D& texture) {
      m_planner.convert(texture.m_residencyIndex, *this);

      return texture.awaitsCompression();
    });

    m_statistics.awaitingCompression = static_cast<uint32_t>(m_pendingTextures.size());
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
      .bytes = mipTailBytes(extent.width, extent.height, texture.getMipLevels(), texture.getSource().format),
      .levels = static_cast<uint8_t>(texture.getMipLevels()),
      .maxLevels = static_cast<uint8_t>(most),
      .floorLevels = static_cast<uint8_t>(texture.getFloorMipLevels())
    };
  }

  uint8_t ResidencyManager::residentTimesOf(const Texture2D& texture)
  {
    return texture.awaitsCompression() ? uncompressedTimes(texture.getSource().format) : uint8_t { 1 };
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
    const Asset& asset = m_assets[index];

    if (asset.owner.expired())
    {
      return { .gone = true };
    }

    return asset.texture != nullptr ? sampleTexture(index, *asset.texture) : sampleModel(index, *asset.model);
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
      .seen = demand.seen,
      .residentTimes = residentTimesOf(texture)
    };
  }

  ResidencySample ResidencyManager::sampleModel(const uint32_t index,
                                                Model& model)
  {
    const ResidentLevelsStatus status = model.getResidentLevelsStatus();
    const uint32_t levels = m_planner.getItem(index).size.levels;
    const GeometryDemand demand = model.getDemand().take();
    const uint32_t demanded = demand.demandedLevels(levels);

    alertBeyond(std::max(m_planner.knownLevels(index), demanded), levels, model);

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
    if (const std::shared_ptr<Texture2D> texture = lockTexture(m_assets[index]))
    {
      m_textureStreamer.setResidentMips(texture, levels);
    }
    else if (const std::shared_ptr<Model> model = lockModel(m_assets[index]))
    {
      m_modelStreamer.setFinestLevel(model, m_planner.getItem(index).size.levels - levels);
    }
  }

  ResidencyPlanner::ChangedNow ResidencyManager::changeNow(const uint32_t index,
                                                           const uint32_t levels)
  {
    // What a released one held was retired with it
    ResidencyPlanner::ChangedNow changed { .levels = levels };

    if (const std::shared_ptr<Texture2D> texture = lockTexture(m_assets[index]))
    {
      m_textureStreamer.shrinkNow(texture, levels, m_commandPool);
      changed.levels = texture->getResidentMipLevels();
      changed.residentTimes = residentTimesOf(*texture);
    }
    else if (const std::shared_ptr<Model> model = lockModel(m_assets[index]))
    {
      const uint32_t levelCount = m_planner.getItem(index).size.levels;

      const ResidentLevelsStatus status = m_modelStreamer.shrinkNow(model, levelCount - levels, m_commandPool);

      changed.lost = status == ResidentLevelsStatus::sourceFailed;
      changed.levels = levelCount - model->getFinestResidentLevel();
    }

    // Each before the next, which may need its memory
    m_logicalDevice.destroyRetiredBetweenFrames();

    return changed;
  }

} // namespace vke
