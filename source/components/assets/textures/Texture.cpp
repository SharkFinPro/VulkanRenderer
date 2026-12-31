#include "Texture.h"
#include "components/logicalDevice/LogicalDevice.h"
#include "components/physicalDevice/PhysicalDevice.h"
#include "utilities/Images.h"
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
    // Nothing is left of a texture the engine shut down
    if (!m_logicalDevice)
    {
      return;
    }

    // Also when the texture was retired itself: until now an upload may have gone on into its image, and out of it
    Retired retired = takeImage();
    retired.sampler = std::move(m_textureSampler);

    m_logicalDevice->retireHandles(std::move(retired));
  }

  void Texture::destroyVulkanObjects()
  {
    m_imGuiTexture.reset();
    m_imGuiView.clear();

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

    // At what size the application shows it is not known
    m_demand.noteWhole();

    if (!m_imGuiTexture)
    {
      m_imGuiTexture.reset(ImGui_ImplVulkan_AddTexture(
        *m_textureSampler,
        imGuiView(),
        VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL
      ));
    }

    return reinterpret_cast<ImTextureID>(m_imGuiTexture.get());
  }

  vk::ImageView Texture::imGuiView()
  {
    if (m_imGuiViewFormat == vk::Format::eUndefined)
    {
      return *m_textureImageView;
    }

    if (!*m_imGuiView)
    {
      m_imGuiView = Images::createImageView(m_logicalDevice, *m_textureImage, m_imGuiViewFormat,
                                            vk::ImageAspectFlagBits::eColor, m_mipLevels, vk::ImageViewType::e2D, 1);
    }

    return *m_imGuiView;
  }

  bool Texture::isInImGui() const
  {
    return m_imGuiTexture != nullptr;
  }

  vk::DescriptorImageInfo Texture::getImageInfo() const
  {
    return m_imageInfo;
  }

  uint32_t Texture::getImageVersion() const
  {
    return m_imageVersion;
  }

  std::weak_ptr<const void> Texture::replaceImage(ViewedImage image,
                                                  const uint32_t mipLevels)
  {
    // The windows built for the coming frame may show it, and it is recorded in that frame at the latest
    const auto replaced = std::make_shared<Retired>(takeImage());

    if (*replaced->image.image)
    {
      m_logicalDevice->retire(replaced);
    }

    m_textureImageMemory = std::move(image.memory);
    m_textureImage = std::move(image.image);
    m_textureImageView = std::move(image.view);
    m_imGuiViewFormat = image.imGuiViewFormat;
    m_imGuiView = std::move(image.imGuiView);

    m_mipLevels = mipLevels;
    m_imageInfo.imageView = *m_textureImageView;
    ++m_imageVersion;

    return replaced;
  }

  Texture::Retired Texture::takeImage()
  {
    return {
      .image = {
        .memory = std::move(m_textureImageMemory),
        .image = std::move(m_textureImage),
        .view = std::move(m_textureImageView),
        .imGuiViewFormat = m_imGuiViewFormat,
        .imGuiView = std::move(m_imGuiView)
      },
      .imGuiTexture = std::move(m_imGuiTexture)
    };
  }

  void Texture::ImGuiTextureRemover::operator()(const VkDescriptorSet descriptorSet) const
  {
    ImGui_ImplVulkan_RemoveTexture(descriptorSet);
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
