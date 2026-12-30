#ifndef VKE_TEXTURERESIDENCYMANAGER_H
#define VKE_TEXTURERESIDENCYMANAGER_H

#include "ResidencyPlanner.h"
#include "ResidencyStatistics.h"
#include "components/assets/textures/MipChain.h"
#include <vulkan/vulkan.hpp>
#include <cstdint>
#include <memory>
#include <vector>

namespace vke {

  class LogicalDevice;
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
  };

  // Decides how many mip levels each texture that AssetManager loads has: ResidencyPlanner for the textures, whose
  // draws note what they need on them (Texture::getDemand), carried out by TextureStreamer. Frame thread only.
  class TextureResidencyManager final : ResidencyPlanner::Assets {
  public:
    // Everything given outlives this
    TextureResidencyManager(LogicalDevice& logicalDevice,
                            TextureStreamer& streamer,
                            vk::CommandPool commandPool,
                            bool enabled,
                            uint32_t maxDimension);

    // The textures, which may live on, no longer tell it of their demand
    ~TextureResidencyManager() override;

    TextureResidencyManager(const TextureResidencyManager&) = delete;
    TextureResidencyManager& operator=(const TextureResidencyManager&) = delete;

    // The levels to load a texture with, for one that wants the coarsest levels levels at first
    [[nodiscard]] MipsNeeded neededForLoad(uint32_t levels) const;

    // Takes a texture that was just loaded
    void add(const std::shared_ptr<Texture2D>& texture);

    void setEnabled(bool enabled);

    [[nodiscard]] bool isEnabled() const;

    void setMaxDimension(uint32_t maxDimension);

    [[nodiscard]] uint32_t getMaxDimension() const;

    // The rest is AssetManager's functions of the same meaning. The texture is one of its own.
    void setResidentLevels(const Texture2D& texture,
                           uint32_t levels);

    [[nodiscard]] bool preload(const Texture2D& texture,
                               uint32_t levels);

    void pin(const Texture2D& texture);

    void unpin(const Texture2D& texture);

    [[nodiscard]] TextureResidencyState getState(const Texture2D& texture) const;

    // For a memory reclaimer of the device: takes levels away for an allocation of so many bytes and waits for them to be
    // free. Returns whether any are.
    [[nodiscard]] bool reclaim(uint64_t bytes);

    // After something else was loaded, which can be before any frame: has the textures give way at once when use is above
    // the high mark of the budget. Nothing while a frame is recorded.
    void relieve();

    // For the renderer, once per frame that draws objects: whether to note what they need
    [[nodiscard]] bool beginDemand();

    // Once per frame, before TextureStreamer::update
    void update();

    // Of the last update
    [[nodiscard]] const ResidencyStatistics& getStatistics() const;

  private:
    LogicalDevice& m_logicalDevice;
    TextureStreamer& m_streamer;
    vk::CommandPool m_commandPool;

    bool m_enabled;
    // 0 for no limit
    uint32_t m_maxDimension;

    ResidencyPlanner m_planner;

    // By the planner's index
    std::vector<std::weak_ptr<Texture2D>> m_textures;

    ResidencyStatistics m_statistics;

    // Whether objects were drawn since the last update. Without, as while the window is minimized, what they need is
    // not known rather than nothing.
    bool m_drawn = false;

    // Frames until idle blocks of device memory are given back again, and how many there were last
    uint32_t m_trimFrames = 0;
    uint32_t m_trimWait = 0;

    [[nodiscard]] ResidencyPlanner::Memory getMemory() const;

    [[nodiscard]] ResidencySize sizeOf(const Texture2D& texture) const;

    // Has draws that ask for more than known levels of the texture tell the planner
    void alertBeyond(uint32_t known,
                     Texture2D& texture);

    void applyMaxDimension(uint32_t index,
                           const Texture2D& texture);

    void trimMemory(const ResidencyPlanner::Memory& memory);

    [[nodiscard]] ResidencySample sample(uint32_t index) override;

    void change(uint32_t index,
                uint32_t levels) override;

    uint32_t changeNow(uint32_t index,
                       uint32_t levels) override;
  };

} // namespace vke

#endif //VKE_TEXTURERESIDENCYMANAGER_H
