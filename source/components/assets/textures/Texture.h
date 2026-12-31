#ifndef VKE_TEXTURE_H
#define VKE_TEXTURE_H

#include "components/logicalDevice/PooledMemory.h"
#include "components/logicalDevice/DeviceObject.h"
#include "utilities/TextureDemand.h"
#include <imgui.h>
#include <vulkan/vulkan_raii.hpp>
#include <cstdint>
#include <memory>
#include <type_traits>

namespace vke {

  class LogicalDevice;

  class Texture : public DeviceObject {
  public:
    Texture(const std::shared_ptr<LogicalDevice>& logicalDevice,
            vk::SamplerAddressMode samplerAddressMode);

    ~Texture() override;

    [[nodiscard]] vk::WriteDescriptorSet getDescriptorSet(uint32_t binding,
                                                          const vk::DescriptorSet& dstSet) const;

    // For the ImGui windows of the frame being built. Call it again each frame rather than keeping the id: when the mips
    // of the texture change it has another one, and the last goes with the frames that drew it. Costs nothing while it
    // stays the same. Throws std::runtime_error when ImGui shows more textures than EngineConfig::ImGui::maxTextures.
    [[nodiscard]] ImTextureID getImGuiTexture();

    [[nodiscard]] vk::DescriptorImageInfo getImageInfo() const;

    // Changes whenever getImageInfo() does. Whoever keeps a descriptor of the texture compares it, once per frame, with
    // the one its frame slot's set was written at.
    [[nodiscard]] uint32_t getImageVersion() const;

    // Where everything that samples the texture notes, each frame, how finely it does. What is missing here can become
    // blurred when device memory is short. Frame thread only.
    [[nodiscard]] TextureDemand& getDemand()
    {
      return m_demand;
    }

  protected:
    // Whether ImGui was given the image, so that the windows built for the coming frame may show it
    [[nodiscard]] bool isInImGui() const;

    // Destroys the ImGui descriptor set, the view, sampler, image and memory.
    void destroyVulkanObjects() override;

    // An image, its views and its memory, which is destroyed last
    struct ViewedImage {
      PooledMemory memory;
      vk::raii::Image image = nullptr;
      vk::raii::ImageView view = nullptr;
      // For an sRGB image, the UNORM format ImGui takes it through; the view is made when ImGui first asks
      vk::Format imGuiViewFormat = vk::Format::eUndefined;
      vk::raii::ImageView imGuiView = nullptr;
    };

    // Puts another image in the place of the texture's own, which is retired with the ImGui descriptor set that shows it.
    // Between frames only: nothing recorded in the coming frame may have taken a descriptor yet. What it returns has
    // expired once the replaced image is destroyed.
    std::weak_ptr<const void> replaceImage(ViewedImage image,
                                           uint32_t mipLevels);

    // Declared before the image bound to it, so the image is destroyed first
    PooledMemory m_textureImageMemory;
    vk::raii::Image m_textureImage = nullptr;
    vk::raii::ImageView m_textureImageView = nullptr;
    vk::raii::Sampler m_textureSampler = nullptr;

    vk::DescriptorImageInfo m_imageInfo{};

    uint32_t m_mipLevels = 1;

    void createTextureSampler(const std::shared_ptr<LogicalDevice>& logicalDevice,
                              vk::SamplerAddressMode addressMode);

    virtual void createImageView(const std::shared_ptr<LogicalDevice>& logicalDevice) = 0;

  private:
    struct ImGuiTextureRemover {
      void operator()(VkDescriptorSet descriptorSet) const;
    };

    // The descriptor set that is the image's id in ImGui. The ImGui context must exist when it goes.
    using ImGuiTexture = std::unique_ptr<std::remove_pointer_t<VkDescriptorSet>, ImGuiTextureRemover>;

    // What frames in flight may use, destroyed as one. The set goes first.
    struct Retired {
      ViewedImage image;
      vk::raii::Sampler sampler = nullptr;
      ImGuiTexture imGuiTexture;
    };

    // Null until the application asks for it
    ImGuiTexture m_imGuiTexture;

    // ViewedImage's, of the current image
    vk::Format m_imGuiViewFormat = vk::Format::eUndefined;
    vk::raii::ImageView m_imGuiView = nullptr;

    // What ImGui samples, making the UNORM view of an sRGB image the first time
    [[nodiscard]] vk::ImageView imGuiView();

    uint32_t m_imageVersion = 0;

    TextureDemand m_demand;

    // Moves the image and its ImGui descriptor set out of the texture
    [[nodiscard]] Retired takeImage();
  };

} // namespace vke

#endif //VKE_TEXTURE_H
