#include "Texture.h"
#include "components/logicalDevice/LogicalDevice.h"
#include "components/physicalDevice/PhysicalDevice.h"
#include <imgui_impl_vulkan.h>
#include <utility>

namespace vke {

  Texture::Texture(const std::shared_ptr<LogicalDevice>& logicalDevice,
                   const vk::SamplerAddressMode samplerAddressMode)
    : DeviceObject(logicalDevice, ResourceKind::texture)
  {
    createTextureSampler(logicalDevice, samplerAddressMode);

    m_imageInfo.imageLayout = vk::ImageLayout::eShaderReadOnlyOptimal;
  }

  Texture::~Texture()
  {
    // A texture the engine shut down has nothing left to remove
    removeImGuiTextures();
  }

  void Texture::destroyVulkanObjects()
  {
    removeImGuiTextures();

    m_imageInfo = vk::DescriptorImageInfo{};

    m_textureImageView.clear();
    m_textureSampler.clear();
    m_textureImage.clear();
    m_textureImageMemory.clear();
  }

  vk::WriteDescriptorSet Texture::getDescriptorSet(const uint32_t binding,
                                                   const vk::DescriptorSet& dstSet) const
  {
    return vk::WriteDescriptorSet{
      .dstSet = dstSet,
      .dstBinding = binding,
      .dstArrayElement = 0,
      .descriptorCount = 1,
      .descriptorType = vk::DescriptorType::eCombinedImageSampler,
      .pImageInfo = &m_imageInfo,
      .pBufferInfo = nullptr,
      .pTexelBufferView = nullptr
    };
  }

  ImTextureID Texture::getImGuiTexture()
  {
    requireActive("Texture::getImGuiTexture");

    if (!m_imGuiTexture)
    {
      m_imGuiTexture = ImGui_ImplVulkan_AddTexture(
        *m_textureSampler,
        *m_textureImageView,
        VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL
      );
    }

    return reinterpret_cast<ImTextureID>(static_cast<VkDescriptorSet>(m_imGuiTexture));
  }

  vk::DescriptorImageInfo Texture::getImageInfo() const
  {
    return m_imageInfo;
  }

  uint32_t Texture::getImageVersion() const
  {
    return m_imageVersion;
  }

  bool Texture::isShownByImGui() const
  {
    return m_imGuiTexture || !m_shownImages.empty();
  }

  void Texture::replaceImage(ViewedImage image,
                             const uint32_t mipLevels)
  {
    ViewedImage replaced {
      .memory = std::move(m_textureImageMemory),
      .image = std::move(m_textureImage),
      .view = std::move(m_textureImageView)
    };

    if (m_imGuiTexture)
    {
      m_shownImages.push_back({ .image = std::move(replaced), .imGuiTexture = m_imGuiTexture });
      m_imGuiTexture = nullptr;
    }
    else if (*replaced.image)
    {
      m_logicalDevice->retireHandles(std::move(replaced));
    }

    m_textureImageMemory = std::move(image.memory);
    m_textureImage = std::move(image.image);
    m_textureImageView = std::move(image.view);

    m_mipLevels = mipLevels;
    m_imageInfo.imageView = *m_textureImageView;
    ++m_imageVersion;
  }

  void Texture::removeImGuiTextures()
  {
    if (m_imGuiTexture)
    {
      ImGui_ImplVulkan_RemoveTexture(m_imGuiTexture);
      m_imGuiTexture = nullptr;
    }

    for (const ShownImage& shown : m_shownImages)
    {
      ImGui_ImplVulkan_RemoveTexture(shown.imGuiTexture);
    }

    m_shownImages.clear();
  }

  void Texture::createTextureSampler(const std::shared_ptr<LogicalDevice>& logicalDevice,
                                     const vk::SamplerAddressMode addressMode)
  {
    const vk::PhysicalDeviceProperties deviceProperties = logicalDevice->getPhysicalDevice()->getDeviceProperties();

    const vk::SamplerCreateInfo samplerCreateInfo{
      .magFilter = vk::Filter::eLinear,
      .minFilter = vk::Filter::eLinear,
      .mipmapMode = vk::SamplerMipmapMode::eLinear,
      .addressModeU = addressMode,
      .addressModeV = addressMode,
      .addressModeW = addressMode,
      .mipLodBias = 0.0f,
      .anisotropyEnable = vk::True,
      .maxAnisotropy = deviceProperties.limits.maxSamplerAnisotropy,
      .compareEnable = vk::False,
      .compareOp = vk::CompareOp::eAlways,
      .minLod = 0.0f,
      .maxLod = vk::LodClampNone,
      .borderColor = vk::BorderColor::eIntOpaqueBlack,
      .unnormalizedCoordinates = vk::False
    };

    m_textureSampler = logicalDevice->createSampler(samplerCreateInfo);

    m_imageInfo.sampler = *m_textureSampler;
  }

} // namespace vke
