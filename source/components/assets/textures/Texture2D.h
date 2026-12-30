#ifndef VKE_TEXTURE2D_H
#define VKE_TEXTURE2D_H

#include "MipChain.h"
#include "Texture.h"
#include "components/logicalDevice/MemoryRecovery.h"
#include "utilities/UploadSchedule.h"
#include <cstdint>
#include <optional>

namespace vke {

  class UploadQueue;
  struct UploadRequest;
  struct UploadState;

  // Which of a new texture's mip levels are there when loading it returns
  enum class TextureResidency : uint8_t {
    // All of them
    full,
    // The floor alone: those of at most 64 texels a side, or all of a smaller texture
    floor
  };

  // A texture from an image file with a full mip chain, of which the GPU holds the coarsest levels: all of them, unless
  // AssetManager::setResidentMips says otherwise. The image has exactly those levels, so a sampler can reach no other,
  // and the memory of the rest is free. Changing them replaces the image (TextureStreamer).
  class Texture2D final : public Texture {
  public:
    explicit Texture2D(const std::shared_ptr<LogicalDevice>& logicalDevice,
                       vk::CommandPool commandPool,
                       const char* path,
                       vk::SamplerAddressMode samplerAddressMode,
                       TextureResidency residency = TextureResidency::full);

    ~Texture2D() override;

    // Of the whole texture, whatever is resident
    [[nodiscard]] vk::Extent2D getExtent() const;

    [[nodiscard]] vk::Image getImage() const;

    // Levels of the whole chain
    [[nodiscard]] uint32_t getMipLevels() const;

    // Levels the texture never goes without
    [[nodiscard]] uint32_t getFloorMipLevels() const;

    // Levels the GPU holds, counted from the coarsest
    [[nodiscard]] uint32_t getResidentMipLevels() const;

    [[nodiscard]] const TextureSource& getSource() const;

    // The size of the image itself, which is that of the finest resident level
    [[nodiscard]] vk::Extent2D getResidentExtent() const;

    // How its color is stored, which its format says
    [[nodiscard]] static MipEncoding getEncoding();

  protected:
    void destroyVulkanObjects() override;

  private:
    friend class TextureStreamer;

    // The image that takes the texture's place once everything is in it
    struct Change {
      ViewedImage image;
      uint32_t mipLevels = 0;
      bool begun = false;
      MipUploadCursor cursor;
      std::shared_ptr<UploadState> upload;
    };

    TextureSource m_source;

    uint32_t m_width = 0;
    uint32_t m_height = 0;

    // The texel bytes LogicalDevice counts for this texture
    uint64_t m_residentBytes = 0;

    std::optional<Change> m_change;

    // The steps of a change of the resident levels, for TextureStreamer. Until finishChange the texture shows what it
    // did. Dropping the texture at any step is safe.

    // Creates the image for the coarsest mipLevels levels. Returns false without memory for it.
    [[nodiscard]] bool beginChange(uint32_t mipLevels);

    // Of the levels the texture does not hold yet
    [[nodiscard]] uint64_t getChangeBytesLeft() const;

    // Enqueues the next part of the change: at most about allowedBytes of the new levels, coarsest first, out of chain,
    // which is not read when there are none. Returns false without memory to stage it, and the change is then dropped.
    [[nodiscard]] bool uploadChange(const MipChain& chain,
                                    uint64_t allowedBytes,
                                    UploadQueue& uploadQueue);

    // Whether all of the change was uploaded in frames before this one
    [[nodiscard]] bool isChangeReady() const;

    // Shows the new image. Between the upload queue's beginFrame and the first command of the frame.
    void finishChange();

    void dropChange();

    // Uploads what the constructor promises through the same steps, and waits for it
    void load(vk::CommandPool commandPool,
              TextureResidency residency);

    void createChange(uint32_t mipLevels,
                      MemoryRecovery recovery);

    // The next part of the change, written into request's staging buffer
    void fillRequest(UploadRequest& request,
                     const MipChain& chain,
                     uint64_t allowedBytes);

    // The size of an image that holds the coarsest mipLevels levels
    [[nodiscard]] vk::Extent2D extentFor(uint32_t mipLevels) const;

    // Tells the device's statistics how much of the chain is resident
    void updateResidentBytes();

    // The change's
    void createImageView(const std::shared_ptr<LogicalDevice>& logicalDevice) override;
  };

} // namespace vke

#endif //VKE_TEXTURE2D_H
