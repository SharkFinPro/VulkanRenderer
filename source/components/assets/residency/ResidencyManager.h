#ifndef VKE_RESIDENCYMANAGER_H
#define VKE_RESIDENCYMANAGER_H

#include "PendingAssets.h"
#include "ResidencyPlanner.h"
#include "ResidencyStatistics.h"
#include "components/assets/objects/Model.h"
#include "components/assets/textures/MipChain.h"
#include <vulkan/vulkan.hpp>
#include <cstdint>
#include <memory>
#include <span>
#include <vector>

namespace vke {

  class DerivedDataCache;
  class LogicalDevice;
  class ModelStreamer;
  class Texture2D;
  class TextureStreamer;

  // How many mip levels the GPU holds of a texture and why, see AssetManager::getTextureResidency. Levels are counted
  // from the coarsest.
  struct TextureResidencyState {
    uint32_t residentLevels = 0;
    // What draws needed when the manager last looked, held for a while after they need less, and at most maxLevels: 0
    // when nothing drew it. The manager looks at each texture in turn, less often while it has nothing to do, but in the
    // next frame at one that needs more. For a new texture what it came with.
    uint32_t demandedLevels = 0;
    // The most it may have, by AssetManager::setMaxTextureDimension
    uint32_t maxLevels = 0;
    ResidencyControl control = ResidencyControl::automatic;
    uint64_t residentBytes = 0;
    // Whether the resident levels are block compressed (EngineConfig::Assets::textureCompression)
    bool compressed = false;
  };

  // Which levels of detail the GPU holds of a model and why, see AssetManager::getModelResidency. Levels are numbered
  // from the finest, 0 for the model itself, and all of a model's from one on are there.
  struct ModelResidencyState {
    // The model itself included: 1 until its coarser levels are made, and for one that gets none
    uint32_t levelCount = 1;
    uint32_t finestResidentLevel = 0;
    // The finest its objects were drawn with when the manager last looked, held for a while after they need less, and
    // none finer than finestAllowedLevel: levelCount when nothing drew it. For a new model what it came with.
    uint32_t demandedLevel = 0;
    // By AssetManager::setFinestModelLod
    uint32_t finestAllowedLevel = 0;
    ResidencyControl control = ResidencyControl::automatic;
    // Of its vertices, indices and acceleration structure
    uint64_t residentBytes = 0;
  };

  // EngineConfig::Assets::Residency
  struct ResidencySettings {
    bool enabled = true;
    // 0 for no limit
    uint32_t maxTextureDimension = 0;
    uint32_t finestModelLod = 0;
    bool keepModelGeometry = false;
  };

  // Decides how many mip levels each texture that AssetManager loads has, and which levels of detail each of its models:
  // ResidencyPlanner for both together, whose draws note what they need on them (Texture::getDemand, Model::getDemand),
  // carried out by TextureStreamer and ModelStreamer. Frame thread only.
  class ResidencyManager final : ResidencyPlanner::Assets {
  public:
    // Everything given outlives this
    ResidencyManager(LogicalDevice& logicalDevice,
                     TextureStreamer& textureStreamer,
                     ModelStreamer& modelStreamer,
                     vk::CommandPool commandPool,
                     const ResidencySettings& settings);

    // The textures and models, which may live on, no longer tell it of their demand
    ~ResidencyManager() override;

    ResidencyManager(const ResidencyManager&) = delete;
    ResidencyManager& operator=(const ResidencyManager&) = delete;

    // The levels to load a texture with, for one that wants the coarsest levels levels at first
    [[nodiscard]] MipsNeeded neededForLoad(uint32_t levels) const;

    // The same for a model
    [[nodiscard]] ModelLevelsNeeded neededForModel(std::shared_ptr<DerivedDataCache> cache) const;

    // Takes a texture that was just loaded
    void add(const std::shared_ptr<Texture2D>& texture);

    // The same for a model, whose coarser levels may come later. One too small for any is left alone.
    void add(const std::shared_ptr<Model>& model);

    void setEnabled(bool enabled);

    [[nodiscard]] bool isEnabled() const;

    void setMaxDimension(uint32_t maxDimension);

    [[nodiscard]] uint32_t getMaxDimension() const;

    void setFinestModelLod(uint32_t level);

    [[nodiscard]] uint32_t getFinestModelLod() const;

    // Whether objects are drawn at their models' coarser levels. If not, each needs all of its model.
    void setModelLodsEnabled(bool enabled);

    // The rest is AssetManager's functions of the same meaning. The texture is one of its own.
    void setResidentLevels(const Texture2D& texture,
                           uint32_t levels);

    [[nodiscard]] bool preload(const Texture2D& texture,
                               uint32_t levels);

    void pin(const Texture2D& texture);

    void unpin(const Texture2D& texture);

    [[nodiscard]] TextureResidencyState getState(const Texture2D& texture) const;

    // finest is by its number from the model itself. Always true for a model that has no levels to gain or lose.
    [[nodiscard]] bool preload(const Model& model,
                               uint32_t finest);

    void pin(const Model& model);

    void unpin(const Model& model);

    [[nodiscard]] ModelResidencyState getState(const Model& model) const;

    // For a memory reclaimer of the device: takes levels away for an allocation of so many bytes and waits for them to be
    // free. Returns whether any are.
    [[nodiscard]] bool reclaim(uint64_t bytes);

    // After something else was loaded, which can be before any frame: has what is there give way at once when use is above
    // the high mark of the budget. Nothing while a frame is recorded.
    void relieve();

    // For the renderer, once per frame that draws objects: whether to note what they need
    [[nodiscard]] bool beginDemand();

    // For the renderer: how many objects the last frame drew at a coarser level of detail than was chosen for them
    void noteCoarserObjects(uint32_t count);

    // Once per frame, before the streamers' updates
    void update();

    // Of the last update
    [[nodiscard]] const ResidencyStatistics& getStatistics() const;

  private:
    LogicalDevice& m_logicalDevice;
    TextureStreamer& m_textureStreamer;
    ModelStreamer& m_modelStreamer;
    vk::CommandPool m_commandPool;

    ResidencySettings m_settings;
    bool m_modelLodsEnabled = false;

    ResidencyPlanner m_planner;

    // A texture or a model. Whether the pointer still points to one is what the weak one beside it says, which takes no
    // atomic operation: assets are only released on this thread.
    struct Asset {
      Texture2D* texture = nullptr;
      Model* model = nullptr;
      std::weak_ptr<const void> owner;
      // What the model takes at each number of levels, for the planner
      std::unique_ptr<uint64_t[]> modelBytes;
    };

    // By the planner's index
    std::vector<Asset> m_assets;

    // Models whose levels are still being made
    PendingAssets<Model> m_pendingModels;

    // Textures that are still to be compressed
    PendingAssets<Texture2D> m_pendingTextures;

    ResidencyStatistics m_statistics;
    uint32_t m_coarserObjects = 0;

    // Whether objects were drawn since the last update. Without, as while the window is minimized, what they need is
    // not known rather than nothing.
    bool m_drawn = false;

    // Frames until idle blocks of device memory are given back again, and how many there were last
    uint32_t m_trimFrames = 0;
    uint32_t m_trimWait = 0;

    [[nodiscard]] ResidencyPlanner::Memory getMemory() const;

    // Null when the asset is no texture, or was released
    [[nodiscard]] static std::shared_ptr<Texture2D> lockTexture(const Asset& asset);

    [[nodiscard]] static std::shared_ptr<Model> lockModel(const Asset& asset);

    // The same with what was loaded since the last frame
    [[nodiscard]] ResidencyPlanner::Memory getMemoryNow() const;

    [[nodiscard]] ResidencySize sizeOf(const Texture2D& texture) const;

    // How many times the size's bytes what it holds takes
    [[nodiscard]] static uint8_t residentTimesOf(const Texture2D& texture);

    // Sets the bytes at each number of levels up, which the size refers to
    [[nodiscard]] ResidencySize sizeOf(const Model& model,
                                       std::unique_ptr<uint64_t[]>& bytes) const;

    // The most levels a model of so many may have
    [[nodiscard]] uint32_t maxLevelsOf(uint32_t levelCount,
                                       uint32_t floorLevels) const;

    // Counted from the coarsest. All that it may have when it is drawn whole.
    [[nodiscard]] uint32_t floorLevelsOf(const Model& model) const;

    // Puts an asset at the index the planner gave it
    void place(uint32_t index,
               Asset asset);

    // Has draws that ask for more than known levels tell the planner
    void alertBeyond(uint32_t known,
                     Texture2D& texture);

    // levelCount is how many the planner knows of
    static void alertBeyond(uint32_t known,
                            uint32_t levelCount,
                            Model& model);

    // Tells the planner of the model's levels if they were made. Returns whether they are still to come.
    [[nodiscard]] bool awaitsLevels(const Model& model);

    void applyMaxLevels(uint32_t index,
                        uint32_t maxLevels);

    void applyModelLimits();

    void trimMemory(const ResidencyPlanner::Memory& memory);

    [[nodiscard]] ResidencySample sample(uint32_t index) override;

    [[nodiscard]] ResidencySample sampleTexture(uint32_t index,
                                                Texture2D& texture);

    [[nodiscard]] ResidencySample sampleModel(uint32_t index,
                                              Model& model);

    void change(uint32_t index,
                uint32_t levels) override;

    ResidencyPlanner::ChangedNow changeNow(uint32_t index,
                                           uint32_t levels) override;
  };

} // namespace vke

#endif //VKE_RESIDENCYMANAGER_H
