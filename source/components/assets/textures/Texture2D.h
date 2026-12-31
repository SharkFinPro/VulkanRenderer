#ifndef VKE_TEXTURE2D_H
#define VKE_TEXTURE2D_H

#include "MipChain.h"
#include "Texture.h"
#include "components/logicalDevice/MemoryRecovery.h"
#include "utilities/UploadSchedule.h"
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <vector>

namespace vke {

  class Material;
  class UploadQueue;
  struct UploadRequest;
  struct UploadState;

  // Which of a new texture's mip levels are there when loading it returns
  enum class TextureResidency : uint8_t {
    // All of them
    full,
    // The floor alone: the levels of at most 64 texels a side, which are all of a texture that small
    floor
  };

  // What a texture's color channels hold. Alpha is linear in both.
  enum class TextureContent : uint8_t {
    // sRGB encoded colors, decoded when sampled in the linear lighting space
    color,
    // Normals, masks, numbers: read as stored, never compressed, and every channel of the coarser levels is averaged by
    // itself
    data
  };

  // How the last change of a texture's resident levels stands, whether the application asked for it or the engine did
  enum class ResidentMipsStatus : uint8_t {
    // None was asked for
    none,
    // Under way. Losing levels waits here for memory too, and does not fail without it.
    changing,
    // The texture holds what was asked for
    complete,
    // The texture stays as it was: its source cannot be read, or is another image now. Asking again reads it again.
    sourceFailed,
    // The texture stays as it was: there was no memory for more levels. Worth asking for again once some was freed.
    outOfMemory
  };

  // A texture from an image file with a full mip chain, of which the GPU holds the coarsest levels: all of them, unless
  // ResidencyManager or AssetManager::setResidentMips says otherwise. The image has exactly those levels, so a
  // sampler can reach no other, and the memory of the rest is free. Changing them replaces the image (TextureStreamer).
  class Texture2D final : public Texture {
  public:
    // Reads the source and waits for the upload of the levels needed. jobPool shares the work of making them.
    explicit Texture2D(const std::shared_ptr<LogicalDevice>& logicalDevice,
                       vk::CommandPool commandPool,
                       TextureSource source,
                       vk::SamplerAddressMode samplerAddressMode,
                       const MipsNeeded& needed = {},
                       JobPool* jobPool = nullptr,
                       TextureContent content = TextureContent::color);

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

    [[nodiscard]] ResidentMipsStatus getResidentMipsStatus() const;

    // With the size of the whole texture
    [[nodiscard]] const TextureSource& getSource() const;

    // The size of the image itself, which is that of the finest resident level
    [[nodiscard]] vk::Extent2D getResidentExtent() const;

    // How the levels it holds are stored
    [[nodiscard]] MipFormat getFormat() const;

    // Whether they are block compressed
    [[nodiscard]] bool isCompressed() const;

    // Whether they are uncompressed only until compressed ones take their place
    [[nodiscard]] bool awaitsCompression() const;

    // The texel bytes of the levels it holds
    [[nodiscard]] uint64_t getResidentBytes() const;

    [[nodiscard]] TextureContent getContent() const;

    // How its levels are averaged, and whether its format is an sRGB one: srgb for color in the linear lighting space,
    // linear for color in the display space, data for data
    [[nodiscard]] MipEncoding getEncoding() const;

    // Copies the levels it holds back from the GPU, as they are stored there, and waits for that. Between frames only.
    [[nodiscard]] MipChain readBack(vk::CommandPool commandPool) const;

    // The materials that hold a descriptor of the texture, for AssetManager, which tells it of each. Some may be gone.
    void addMaterial(const std::shared_ptr<Material>& material);

    [[nodiscard]] const std::vector<std::weak_ptr<Material>>& getMaterials() const;

  protected:
    void destroyVulkanObjects() override;

  private:
    friend class ResidencyManager;
    friend class TextureStreamer;

    // The image that takes the texture's place once everything is in it
    struct Change {
      ViewedImage image;
      uint32_t mipLevels = 0;
      MipFormat format = MipFormat::rgba8;
      bool begun = false;
      MipUploadCursor cursor;
      std::shared_ptr<UploadState> upload;
    };

    TextureSource m_source;

    TextureContent m_content = TextureContent::color;
    MipEncoding m_encoding = MipEncoding::linear;

    MipFormat m_format = MipFormat::rgba8;

    // The texel bytes LogicalDevice counts for this texture: 0 until it is loaded
    struct TexelBytes {
      uint64_t resident = 0;
      uint64_t compressed = 0;
      uint64_t full = 0;
    };

    TexelBytes m_countedBytes;

    std::optional<Change> m_change;

    std::vector<std::weak_ptr<Material>> m_materials;
    size_t m_materialPruneThreshold = 16;

    // TextureStreamer's, kept here so that it need not search for them. The id is that of its change while the status is
    // changing.
    ResidentMipsStatus m_residentMipsStatus = ResidentMipsStatus::none;
    uint64_t m_changeId = 0;

    // ResidencyManager's, for a texture that AssetManager loaded
    uint32_t m_residencyIndex = 0;

    // The steps of a change of the resident levels, for TextureStreamer. Until finishChange the texture shows what it
    // did. Dropping the texture at any step is safe.

    // Creates the image for the coarsest mipLevels levels in the format. Returns false without memory for it.
    [[nodiscard]] bool beginChange(uint32_t mipLevels,
                                   MipFormat format);

    // Of the levels the texture does not hold yet
    [[nodiscard]] uint64_t getChangeBytesLeft() const;

    // The texel bytes of the change's image, all of its levels; 0 without one
    [[nodiscard]] uint64_t getChangeImageBytes() const;

    // Enqueues the next part of the change: at most about allowedBytes of the new levels, coarsest first, out of chain,
    // which is not read when there are none. Returns false without memory to stage it, and the change is then dropped.
    [[nodiscard]] bool uploadChange(const MipChain& chain,
                                    uint64_t allowedBytes,
                                    UploadQueue& uploadQueue);

    // Whether all of the change was uploaded in frames before this one
    [[nodiscard]] bool isChangeReady() const;

    // Shows the new image. Between the upload queue's beginFrame and the first command of the frame. What it returns has
    // expired once the image before it is destroyed.
    std::weak_ptr<const void> finishChange();

    void dropChange();

    // Shows fewer levels when it returns, having waited for the copy. Not while a change is under way. Returns false,
    // with the texture as it was, without memory for them.
    [[nodiscard]] bool shrinkNow(uint32_t mipLevels,
                                 vk::CommandPool commandPool);

    // Uploads what the constructor promises through the same steps, and waits for it
    void load(vk::CommandPool commandPool,
              const MipsNeeded& needed,
              JobPool* jobPool);

    void createChange(uint32_t mipLevels,
                      MipFormat format,
                      MemoryRecovery recovery);

    // How many of the coarsest levels an image of so many in the format can take over from the texture's: none from one
    // in another format
    [[nodiscard]] uint32_t keptLevels(uint32_t mipLevels,
                                      MipFormat format) const;

    // The texel bytes of the coarsest mipLevels levels in the format
    [[nodiscard]] uint64_t texelBytes(uint32_t mipLevels,
                                      MipFormat format) const;

    // The next part of the change, written into request's staging buffer
    void fillRequest(UploadRequest& request,
                     const MipChain& chain,
                     uint64_t allowedBytes);

    // The size of an image that holds the coarsest mipLevels levels
    [[nodiscard]] vk::Extent2D extentFor(uint32_t mipLevels) const;

    // Tells the device's statistics what the texture takes now
    void countBytes(const TexelBytes& bytes);

    // The change's
    void createImageView(const std::shared_ptr<LogicalDevice>& logicalDevice) override;
  };

} // namespace vke

#endif //VKE_TEXTURE2D_H
