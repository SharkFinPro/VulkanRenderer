#include "RenderTargetLayouts.h"
#include "components/logicalDevice/LogicalDevice.h"
#include <array>

namespace vke {

  RenderTargetLayouts::RenderTargetLayouts(const std::shared_ptr<LogicalDevice>& logicalDevice)
  {
    constexpr vk::SamplerCreateInfo samplerInfo {
      .magFilter = vk::Filter::eLinear,
      .minFilter = vk::Filter::eLinear,
      .mipmapMode = vk::SamplerMipmapMode::eLinear,
      .addressModeU = vk::SamplerAddressMode::eClampToEdge,
      .addressModeV = vk::SamplerAddressMode::eClampToEdge,
      .addressModeW = vk::SamplerAddressMode::eClampToEdge,
      .mipLodBias = 0.0f,
      .anisotropyEnable = vk::False,
      .maxAnisotropy = 1.0f,
      .compareEnable = vk::False,
      .compareOp = vk::CompareOp::eAlways,
      .minLod = 0.0f,
      .maxLod = 0.0f,
      .borderColor = vk::BorderColor::eIntOpaqueBlack,
      .unnormalizedCoordinates = vk::False
    };

    m_sampler = logicalDevice->createSampler(samplerInfo);

    auto maskSamplerInfo = samplerInfo;
    maskSamplerInfo.magFilter = vk::Filter::eNearest;
    maskSamplerInfo.minFilter = vk::Filter::eNearest;
    maskSamplerInfo.mipmapMode = vk::SamplerMipmapMode::eNearest;

    m_maskSampler = logicalDevice->createSampler(maskSamplerInfo);

    const auto createLayout = [&logicalDevice](const vk::ArrayProxy<const vk::DescriptorSetLayoutBinding>& bindings) {
      return logicalDevice->createDescriptorSetLayout({
        .bindingCount = bindings.size(),
        .pBindings = bindings.data()
      });
    };

    constexpr vk::DescriptorSetLayoutBinding sampledImage {
      .binding = 0,
      .descriptorType = vk::DescriptorType::eCombinedImageSampler,
      .descriptorCount = 1,
      .stageFlags = vk::ShaderStageFlagBits::eFragment
    };

    m_offscreenImageLayout = createLayout({ sampledImage });

    m_outlineMaskLayout = createLayout({ sampledImage });

    constexpr std::array<vk::DescriptorSetLayoutBinding, 2> sampledImages {{
      sampledImage,
      {
        .binding = 1,
        .descriptorType = vk::DescriptorType::eCombinedImageSampler,
        .descriptorCount = 1,
        .stageFlags = vk::ShaderStageFlagBits::eFragment
      }
    }};

    m_rayTracingImagesLayout = createLayout(sampledImages);

    constexpr std::array<vk::DescriptorSetLayoutBinding, 2> storageImages {{
      {
        .binding = 0,
        .descriptorType = vk::DescriptorType::eStorageImage,
        .descriptorCount = 1,
        .stageFlags = vk::ShaderStageFlagBits::eRaygenKHR
      },
      {
        .binding = 1,
        .descriptorType = vk::DescriptorType::eStorageImage,
        .descriptorCount = 1,
        .stageFlags = vk::ShaderStageFlagBits::eRaygenKHR
      }
    }};

    m_rayTracingOutputLayout = createLayout(storageImages);
  }

  vk::DescriptorSetLayout RenderTargetLayouts::getOffscreenImageDescriptorSetLayout() const
  {
    return *m_offscreenImageLayout;
  }

  vk::DescriptorSetLayout RenderTargetLayouts::getOutlineMaskDescriptorSetLayout() const
  {
    return *m_outlineMaskLayout;
  }

  vk::DescriptorSetLayout RenderTargetLayouts::getRayTracingImagesDescriptorSetLayout() const
  {
    return *m_rayTracingImagesLayout;
  }

  vk::DescriptorSetLayout RenderTargetLayouts::getRayTracingOutputDescriptorSetLayout() const
  {
    return *m_rayTracingOutputLayout;
  }

  vk::Sampler RenderTargetLayouts::getSampler() const
  {
    return *m_sampler;
  }

  vk::Sampler RenderTargetLayouts::getMaskSampler() const
  {
    return *m_maskSampler;
  }

} // namespace vke
