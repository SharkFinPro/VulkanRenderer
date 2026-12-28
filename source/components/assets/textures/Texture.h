#ifndef VKE_TEXTURE_H
#define VKE_TEXTURE_H

#include "components/logicalDevice/PooledMemory.h"
#include "components/logicalDevice/DeviceObject.h"
#include <imgui.h>
#include <vulkan/vulkan_raii.hpp>
#include <memory>

namespace vke {

  class LogicalDevice;
  class SingleUseCommandBuffer;

  class Texture : public DeviceObject {
  public:
    Texture(const std::shared_ptr<LogicalDevice>& logicalDevice,
            vk::SamplerAddressMode samplerAddressMode);

    ~Texture() override;

    [[nodiscard]] vk::WriteDescriptorSet getDescriptorSet(uint32_t binding,
                                                          const vk::DescriptorSet& dstSet) const;

    [[nodiscard]] ImTextureID getImGuiTexture();

    [[nodiscard]] vk::DescriptorImageInfo getImageInfo() const;

  protected:
    // Removes the ImGui descriptor set, then destroys the view, sampler, image and memory.
    void destroyVulkanObjects() override;

    // Declared before the image bound to it, so the image is destroyed first
    PooledMemory m_textureImageMemory;
    vk::raii::Image m_textureImage = nullptr;
    vk::raii::ImageView m_textureImageView = nullptr;
    vk::raii::Sampler m_textureSampler = nullptr;

    vk::DescriptorImageInfo m_imageInfo{};

    uint32_t m_mipLevels = 1;

    vk::DescriptorSet m_imGuiTexture{};

    static void generateMipmaps(const std::shared_ptr<LogicalDevice>& logicalDevice,
                                vk::CommandPool commandPool,
                                vk::Image image,
                                vk::Format imageFormat,
                                int32_t texWidth,
                                int32_t texHeight,
                                uint32_t mipLevels);

    static void blitImage(const SingleUseCommandBuffer& commandBuffer,
                          vk::Image image,
                          uint32_t mipLevel,
                          int32_t mipWidth,
                          int32_t mipHeight);

    static void transitionMipLevelToTransferSrc(const SingleUseCommandBuffer& commandBuffer,
                                                vk::ImageMemoryBarrier2& barrier,
                                                uint32_t mipLevel);

    static void transitionMipLevelToShaderRead(const SingleUseCommandBuffer& commandBuffer,
                                               vk::ImageMemoryBarrier2& barrier);

    static void transitionFinalMipLevelToShaderRead(const SingleUseCommandBuffer& commandBuffer,
                                                    vk::ImageMemoryBarrier2& barrier,
                                                    uint32_t mipLevel);

    static void recordMipLevelBarrier(const SingleUseCommandBuffer& commandBuffer,
                                      const vk::ImageMemoryBarrier2& barrier);

    void createTextureSampler(const std::shared_ptr<LogicalDevice>& logicalDevice,
                              vk::SamplerAddressMode addressMode);

    virtual void createImageView(const std::shared_ptr<LogicalDevice>& logicalDevice) = 0;
  };

} // namespace vke

#endif //VKE_TEXTURE_H
