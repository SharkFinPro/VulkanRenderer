#ifndef VKE_TEXTURE_H
#define VKE_TEXTURE_H

#include "components/logicalDevice/PooledMemory.h"
#include "components/logicalDevice/DeviceObject.h"
#include <imgui.h>
#include <vulkan/vulkan_raii.hpp>
#include <cstdint>
#include <memory>
#include <vector>

namespace vke {

  class LogicalDevice;

  class Texture : public DeviceObject {
  public:
    Texture(const std::shared_ptr<LogicalDevice>& logicalDevice,
            vk::SamplerAddressMode samplerAddressMode);

    ~Texture() override;

    [[nodiscard]] vk::WriteDescriptorSet getDescriptorSet(uint32_t binding,
                                                          const vk::DescriptorSet& dstSet) const;

    // Stays valid as long as the texture. Where a texture gains finer mips later, call it again each frame to see them.
    [[nodiscard]] ImTextureID getImGuiTexture();

    // Whether an id from getImGuiTexture() may be in use, which the application can keep as long as it likes
    [[nodiscard]] bool isShownByImGui() const;

    [[nodiscard]] vk::DescriptorImageInfo getImageInfo() const;

    // Changes whenever getImageInfo() does. Whoever keeps a descriptor of the texture compares it, once per frame, with
    // the one its frame slot's set was written at.
    [[nodiscard]] uint32_t getImageVersion() const;

  protected:
    // Removes the ImGui descriptor set, then destroys the view, sampler, image and memory.
    void destroyVulkanObjects() override;

    // An image, its view and its memory, which is destroyed last
    struct ViewedImage {
      PooledMemory memory;
      vk::raii::Image image = nullptr;
      vk::raii::ImageView view = nullptr;
    };

    // Puts another image in the place of the texture's own, which is retired, or kept while ImGui may show it. Between
    // frames only: nothing recorded in the coming frame may have taken a descriptor yet.
    void replaceImage(ViewedImage image,
                      uint32_t mipLevels);

    // Declared before the image bound to it, so the image is destroyed first
    PooledMemory m_textureImageMemory;
    vk::raii::Image m_textureImage = nullptr;
    vk::raii::ImageView m_textureImageView = nullptr;
    vk::raii::Sampler m_textureSampler = nullptr;

    vk::DescriptorImageInfo m_imageInfo{};

    uint32_t m_mipLevels = 1;

    vk::DescriptorSet m_imGuiTexture{};

    void createTextureSampler(const std::shared_ptr<LogicalDevice>& logicalDevice,
                              vk::SamplerAddressMode addressMode);

    virtual void createImageView(const std::shared_ptr<LogicalDevice>& logicalDevice) = 0;

  private:
    // A replaced image ImGui may still show, and the descriptor set that is its id
    struct ShownImage {
      ViewedImage image;
      vk::DescriptorSet imGuiTexture;
    };

    std::vector<ShownImage> m_shownImages;

    uint32_t m_imageVersion = 0;

    void removeImGuiTextures();
  };

} // namespace vke

#endif //VKE_TEXTURE_H
