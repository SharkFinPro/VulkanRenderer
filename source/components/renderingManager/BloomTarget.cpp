#include "BloomTarget.h"
#include "RenderTargetLayouts.h"
#include "components/logicalDevice/LogicalDevice.h"
#include "components/physicalDevice/PhysicalDevice.h"
#include "utilities/Images.h"
#include <utility>

namespace vke {

  namespace {

    [[nodiscard]] vk::raii::ImageView createLevelView(const std::shared_ptr<LogicalDevice>& logicalDevice,
                                                      const vk::Image image,
                                                      const vk::Format format,
                                                      const uint32_t level)
    {
      return logicalDevice->createImageView({
        .image = image,
        .viewType = vk::ImageViewType::e2D,
        .format = format,
        .subresourceRange = {
          .aspectMask = vk::ImageAspectFlagBits::eColor,
          .baseMipLevel = level,
          .levelCount = 1,
          .baseArrayLayer = 0,
          .layerCount = 1
        }
      });
    }

  } // namespace

  BloomTarget::BloomTarget(const std::shared_ptr<LogicalDevice>& logicalDevice,
                           const RenderTargetLayouts& layouts,
                           const vk::Extent2D viewExtent)
    : m_viewExtent(viewExtent)
  {
    const vk::Format format = logicalDevice->getPhysicalDevice()->getBloomFormat();

    createImage(logicalDevice, format, bloomMipCount({ viewExtent.width, viewExtent.height }));
    createLevels(logicalDevice, layouts, format);
  }

  void BloomTarget::createImage(const std::shared_ptr<LogicalDevice>& logicalDevice,
                                const vk::Format format,
                                const uint32_t levelCount)
  {
    const BloomExtent levelZero = bloomLevelExtent({ m_viewExtent.width, m_viewExtent.height }, 0);

    auto [image, memory] = Images::createImage(
      logicalDevice,
      {
        .extent = { .width = levelZero.width, .height = levelZero.height, .depth = 1 },
        .mipLevels = levelCount,
        .numSamples = vk::SampleCountFlagBits::e1,
        .format = format,
        .tiling = vk::ImageTiling::eOptimal,
        .usage = vk::ImageUsageFlagBits::eColorAttachment | vk::ImageUsageFlagBits::eSampled,
        .imageType = vk::ImageType::e2D,
        .layerCount = 1,
        .properties = vk::MemoryPropertyFlagBits::eDeviceLocal
      });

    m_image = std::move(image);
    m_memory = std::move(memory);

    logicalDevice->setObjectName(*m_image, "bloom");
  }

  void BloomTarget::createLevels(const std::shared_ptr<LogicalDevice>& logicalDevice,
                                 const RenderTargetLayouts& layouts,
                                 const vk::Format format)
  {
    const uint32_t levelCount = bloomMipCount({ m_viewExtent.width, m_viewExtent.height });
    const vk::DescriptorPoolSize poolSize { vk::DescriptorType::eCombinedImageSampler, levelCount };

    m_descriptorPool = logicalDevice->createDescriptorPool({ .maxSets = levelCount, .poolSizeCount = 1, .pPoolSizes = &poolSize });

    const std::vector setLayouts(levelCount, layouts.getOffscreenImageDescriptorSetLayout());

    auto sets = logicalDevice->allocateDescriptorSets({
      .descriptorPool = *m_descriptorPool,
      .descriptorSetCount = levelCount,
      .pSetLayouts = setLayouts.data()
    });

    m_levelViews.reserve(levelCount);
    m_levelDescriptorSets.reserve(levelCount);

    for (uint32_t level = 0; level < levelCount; ++level)
    {
      m_levelViews.push_back(createLevelView(logicalDevice, *m_image, format, level));

      // The pool frees its sets, so the handles are kept without their RAII owners
      m_levelDescriptorSets.push_back(sets[level].release());

      const vk::DescriptorImageInfo imageInfo {
        .sampler = layouts.getSampler(),
        .imageView = *m_levelViews.back(),
        .imageLayout = vk::ImageLayout::eShaderReadOnlyOptimal
      };

      logicalDevice->updateDescriptorSets(vk::WriteDescriptorSet {
        .dstSet = m_levelDescriptorSets.back(),
        .dstBinding = 0,
        .descriptorCount = 1,
        .descriptorType = vk::DescriptorType::eCombinedImageSampler,
        .pImageInfo = &imageInfo
      });
    }
  }

  uint32_t BloomTarget::getLevelCount() const
  {
    return static_cast<uint32_t>(m_levelViews.size());
  }

  vk::Extent2D BloomTarget::getLevelExtent(const uint32_t level) const
  {
    const BloomExtent extent = bloomLevelExtent({ m_viewExtent.width, m_viewExtent.height }, level);

    return { extent.width, extent.height };
  }

  vk::Image BloomTarget::getImage() const
  {
    return *m_image;
  }

  vk::ImageView BloomTarget::getLevelImageView(const uint32_t level) const
  {
    return *m_levelViews.at(level);
  }

  vk::DescriptorSet BloomTarget::getLevelDescriptorSet(const uint32_t level) const
  {
    return m_levelDescriptorSets.at(level);
  }

} // namespace vke
