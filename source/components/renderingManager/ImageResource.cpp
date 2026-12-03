#include "ImageResource.h"
#include "components/logicalDevice/LogicalDevice.h"
#include "utilities/Images.h"
#include <backends/imgui_impl_vulkan.h>
#include <algorithm>

namespace vke {
  ImageResource::ImageResource(const ImageResourceConfig& config)
    {
      createImage(config);

      createImageView(config);

      transitionImageLayout(config);

      if (config.imageResourceType == ImageResourceType::Resolve)
      {
        m_descriptorSet = ImGui_ImplVulkan_AddTexture(
          config.sampler,
          *m_imageView,
          VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL
        );

        m_descriptorImageInfo = vk::DescriptorImageInfo{
          .sampler = config.sampler,
          .imageView = *m_imageView,
          .imageLayout = vk::ImageLayout::eShaderReadOnlyOptimal
        };
      }

      if (config.imageResourceType == ImageResourceType::RayTracingOutput)
      {
        m_descriptorImageInfo = vk::DescriptorImageInfo{
          .imageView = *m_imageView,
          .imageLayout = vk::ImageLayout::eGeneral
        };
      }
    }

    ImageResource::~ImageResource()
    {
      release();
    }

    void ImageResource::release()
    {
      if (m_descriptorSet)
      {
        ImGui_ImplVulkan_RemoveTexture(m_descriptorSet);
        m_descriptorSet = nullptr;
      }

      m_layerImageViews.clear();
      m_imageView.clear();
      m_image.clear();
      m_imageMemory.clear();
    }

    vk::Image ImageResource::getImage() const
    {
      return m_image;
    }

    vk::ImageView ImageResource::getImageView() const
    {
      return m_imageView;
    }

    vk::ImageView ImageResource::getFaceImageView(const uint32_t face) const
    {
      return getLayerImageView(face);
    }

    vk::ImageView ImageResource::getLayerImageView(const uint32_t layer) const
    {
      return m_layerImageViews.at(layer);
    }

    vk::DescriptorSet ImageResource::getDescriptorSet() const
    {
      return m_descriptorSet;
    }

    const vk::DescriptorImageInfo& ImageResource::getDescriptorImageInfo() const
    {
      return m_descriptorImageInfo;
    }

    void ImageResource::createImage(const ImageResourceConfig& config)
    {
      vk::ImageUsageFlags imageUsageFlags{};

      if (config.imageResourceType == ImageResourceType::Color)
      {
        imageUsageFlags = vk::ImageUsageFlagBits::eColorAttachment;

        if (config.numSamples > vk::SampleCountFlagBits::e1)
        {
          imageUsageFlags |= vk::ImageUsageFlagBits::eTransientAttachment;
        }

        if (getFormat(config) == vk::Format::eR32G32B32A32Uint)
        {
          imageUsageFlags |= vk::ImageUsageFlagBits::eTransferSrc;
        }

        // The outline mask is read back by the composite pass.
        if (getFormat(config) == vk::Format::eR8Uint)
        {
          imageUsageFlags |= vk::ImageUsageFlagBits::eSampled;
        }
      }
      else if (config.imageResourceType == ImageResourceType::Depth)
      {
        imageUsageFlags = vk::ImageUsageFlagBits::eDepthStencilAttachment;

        if (getFormat(config) == vk::Format::eD32Sfloat)
        {
          imageUsageFlags |= vk::ImageUsageFlagBits::eSampled;
        }
      }
      else if (config.imageResourceType == ImageResourceType::Resolve)
      {
        imageUsageFlags = vk::ImageUsageFlagBits::eColorAttachment | vk::ImageUsageFlagBits::eSampled;

        imageUsageFlags |= vk::ImageUsageFlagBits::eTransferDst; // TODO: Don't apply this to everything

        if (getFormat(config) == vk::Format::eR8G8B8A8Unorm)
        {
          imageUsageFlags |= vk::ImageUsageFlagBits::eTransferSrc;
        }
      }
      else if (config.imageResourceType == ImageResourceType::RayTracingOutput)
      {
        imageUsageFlags |= vk::ImageUsageFlagBits::eStorage | vk::ImageUsageFlagBits::eSampled;
      }

      auto [image, imageMemory] = Images::createImage(
        config.logicalDevice,
        {
          .flags = config.isCubeMap ? vk::ImageCreateFlagBits::eCubeCompatible : vk::ImageCreateFlags{},
          .extent = {
            .width = config.extent.width,
            .height = config.extent.height,
            .depth = 1,
          },
          .mipLevels = 1,
          .numSamples = config.numSamples,
          .format = getFormat(config),
          .tiling = vk::ImageTiling::eOptimal,
          .usage = imageUsageFlags,
          .imageType = vk::ImageType::e2D,
          .layerCount = getLayerCount(config),
          .properties = vk::MemoryPropertyFlagBits::eDeviceLocal
        }
      );

      m_image = std::move(image);
      m_imageMemory = std::move(imageMemory);
    }

    void ImageResource::createImageView(const ImageResourceConfig& config)
    {
      vk::ImageAspectFlags imageAspectFlags{};

      if (config.imageResourceType == ImageResourceType::Color ||
          config.imageResourceType == ImageResourceType::Resolve ||
          config.imageResourceType == ImageResourceType::RayTracingOutput)
      {
        imageAspectFlags = vk::ImageAspectFlagBits::eColor;
      }
      else if (config.imageResourceType == ImageResourceType::Depth)
      {
        imageAspectFlags = vk::ImageAspectFlagBits::eDepth;
      }

      const uint32_t layerCount = getLayerCount(config);

      m_imageView = Images::createImageView(
        config.logicalDevice,
        m_image,
        getFormat(config),
        imageAspectFlags,
        1,
        config.isCubeMap ? vk::ImageViewType::eCube
                         : layerCount > 1 ? vk::ImageViewType::e2DArray : vk::ImageViewType::e2D,
        layerCount
      );

      if (layerCount > 1)
      {
        m_layerImageViews.reserve(layerCount);

        for (uint32_t layer = 0; layer < layerCount; ++layer)
        {
          m_layerImageViews.push_back(Images::createImageView(config.logicalDevice, m_image, getFormat(config),
                                                              imageAspectFlags, 1, vk::ImageViewType::e2D, 1, layer));
        }
      }
    }

    void ImageResource::transitionImageLayout(const ImageResourceConfig& config) const
    {
      auto imageLayout = vk::ImageLayout::eUndefined;

      if (config.imageResourceType == ImageResourceType::Color)
      {
        imageLayout = vk::ImageLayout::eColorAttachmentOptimal;
      }
      else if (config.imageResourceType == ImageResourceType::Depth)
      {
        imageLayout = vk::ImageLayout::eDepthStencilAttachmentOptimal;
      }
      else if (config.imageResourceType == ImageResourceType::Resolve)
      {
        imageLayout = vk::ImageLayout::eShaderReadOnlyOptimal;
      }
      else if (config.imageResourceType == ImageResourceType::RayTracingOutput)
      {
        imageLayout = vk::ImageLayout::eGeneral;
      }

      Images::transitionImageLayout(
        config.logicalDevice,
        config.commandPool,
        m_image,
        getFormat(config),
        vk::ImageLayout::eUndefined,
        imageLayout,
        1,
        getLayerCount(config)
      );
    }

    uint32_t ImageResource::getLayerCount(const ImageResourceConfig& config)
    {
      return config.isCubeMap ? 6 : std::max(config.layerCount, 1u);
    }

    vk::Format ImageResource::getFormat(const ImageResourceConfig& config)
    {
      if (config.imageResourceType == ImageResourceType::Color)
      {
        return config.colorFormat;
      }

      if (config.imageResourceType == ImageResourceType::Depth)
      {
        return config.depthFormat;
      }

      if (config.imageResourceType == ImageResourceType::Resolve)
      {
        return config.resolveFormat;
      }

      if (config.imageResourceType == ImageResourceType::RayTracingOutput)
      {
        return config.rayTracingFormat;
      }

      return vk::Format::eUndefined;
    }
} // vke