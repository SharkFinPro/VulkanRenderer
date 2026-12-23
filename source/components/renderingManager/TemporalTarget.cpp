#include "TemporalTarget.h"
#include "RenderTargetFormats.h"
#include "RenderTargetLayouts.h"
#include "components/commandBuffer/CommandBuffer.h"
#include "components/logicalDevice/LogicalDevice.h"
#include "utilities/Images.h"
#include <utility>

namespace vke {

  namespace {

    [[nodiscard]] vk::ImageMemoryBarrier2 imageBarrier(const vk::Image image,
                                                       const vk::PipelineStageFlags2 srcStage,
                                                       const vk::AccessFlags2 srcAccess,
                                                       const vk::PipelineStageFlags2 dstStage,
                                                       const vk::AccessFlags2 dstAccess,
                                                       const vk::ImageLayout oldLayout,
                                                       const vk::ImageLayout newLayout)
    {
      return {
        .srcStageMask = srcStage,
        .srcAccessMask = srcAccess,
        .dstStageMask = dstStage,
        .dstAccessMask = dstAccess,
        .oldLayout = oldLayout,
        .newLayout = newLayout,
        .srcQueueFamilyIndex = vk::QueueFamilyIgnored,
        .dstQueueFamilyIndex = vk::QueueFamilyIgnored,
        .image = image,
        .subresourceRange = {
          .aspectMask = vk::ImageAspectFlagBits::eColor,
          .baseMipLevel = 0,
          .levelCount = 1,
          .baseArrayLayer = 0,
          .layerCount = 1
        }
      };
    }

    constexpr vk::PipelineStageFlags2 fragmentStage = vk::PipelineStageFlagBits2::eFragmentShader;
    constexpr vk::PipelineStageFlags2 attachmentStage = vk::PipelineStageFlagBits2::eColorAttachmentOutput;

  } // namespace

  TemporalTarget::TemporalTarget(const std::shared_ptr<LogicalDevice>& logicalDevice,
                                 const RenderTargetLayouts& layouts,
                                 const vk::Extent2D viewExtent)
    : m_extent(viewExtent)
  {
    createImages(logicalDevice);

    createDescriptorSets(logicalDevice, layouts);
  }

  void TemporalTarget::createImages(const std::shared_ptr<LogicalDevice>& logicalDevice)
  {
    for (size_t i = 0; i < m_images.size(); ++i)
    {
      auto [image, memory] = Images::createImage(
        logicalDevice,
        {
          .extent = { .width = m_extent.width, .height = m_extent.height, .depth = 1 },
          .mipLevels = 1,
          .numSamples = vk::SampleCountFlagBits::e1,
          .format = sceneColorFormat,
          .tiling = vk::ImageTiling::eOptimal,
          .usage = vk::ImageUsageFlagBits::eColorAttachment | vk::ImageUsageFlagBits::eSampled,
          .imageType = vk::ImageType::e2D,
          .layerCount = 1,
          .properties = vk::MemoryPropertyFlagBits::eDeviceLocal
        });

      m_images[i] = std::move(image);
      m_memories[i] = std::move(memory);

      m_views[i] = Images::createImageView(logicalDevice, *m_images[i], sceneColorFormat,
                                           vk::ImageAspectFlagBits::eColor, 1, vk::ImageViewType::e2D, 1);

      logicalDevice->setObjectName(*m_images[i], i == 0 ? "temporalHistory0" : "temporalHistory1");
    }
  }

  void TemporalTarget::createDescriptorSets(const std::shared_ptr<LogicalDevice>& logicalDevice,
                                            const RenderTargetLayouts& layouts)
  {
    const vk::DescriptorPoolSize poolSize { vk::DescriptorType::eCombinedImageSampler, 2 };
    m_descriptorPool = logicalDevice->createDescriptorPool({
      .maxSets = 2,
      .poolSizeCount = 1,
      .pPoolSizes = &poolSize
    });

    const std::array setLayouts { layouts.getOffscreenImageDescriptorSetLayout(),
                                  layouts.getOffscreenImageDescriptorSetLayout() };

    auto sets = logicalDevice->allocateDescriptorSets({
      .descriptorPool = *m_descriptorPool,
      .descriptorSetCount = static_cast<uint32_t>(setLayouts.size()),
      .pSetLayouts = setLayouts.data()
    });

    for (size_t i = 0; i < m_descriptorSets.size(); ++i)
    {
      // The pool frees its sets, so the handles are kept without their RAII owners
      m_descriptorSets[i] = sets[i].release();

      const vk::DescriptorImageInfo imageInfo {
        .sampler = layouts.getSampler(),
        .imageView = *m_views[i],
        .imageLayout = vk::ImageLayout::eShaderReadOnlyOptimal
      };

      logicalDevice->updateDescriptorSets(vk::WriteDescriptorSet {
        .dstSet = m_descriptorSets[i],
        .dstBinding = 0,
        .descriptorCount = 1,
        .descriptorType = vk::DescriptorType::eCombinedImageSampler,
        .pImageInfo = &imageInfo
      });
    }
  }

  vk::Extent2D TemporalTarget::getExtent() const
  {
    return m_extent;
  }

  TemporalFrame TemporalTarget::beginFrame()
  {
    m_frame = m_history.advance();

    return m_frame;
  }

  const TemporalFrame& TemporalTarget::getFrame() const
  {
    return m_frame;
  }

  void TemporalTarget::restart()
  {
    m_history.restart();
  }

  vk::DescriptorSet TemporalTarget::getHistoryDescriptorSet() const
  {
    return m_descriptorSets[m_frame.writeIndex ^ 1u];
  }

  vk::DescriptorSet TemporalTarget::getResultDescriptorSet() const
  {
    return m_descriptorSets[m_frame.writeIndex];
  }

  void TemporalTarget::beginRendering(const std::shared_ptr<CommandBuffer>& commandBuffer)
  {
    const vk::Image written = *m_images[m_frame.writeIndex];

    // The written image's last reads, by the bloom and the tonemap two frames ago and the resolve of the frame before,
    // are done first, and its old contents are discarded
    std::array<vk::ImageMemoryBarrier2, 2> barriers {
      imageBarrier(written, fragmentStage | attachmentStage, vk::AccessFlagBits2::eNone, attachmentStage,
                   vk::AccessFlagBits2::eColorAttachmentWrite, vk::ImageLayout::eUndefined,
                   vk::ImageLayout::eColorAttachmentOptimal)
    };

    uint32_t barrierCount = 1;

    // Only the first frame reads an image no frame has written; it holds nothing and the resolve ignores it, but its
    // layout is the one the set promises
    if (!m_readImageReady)
    {
      const vk::Image read = *m_images[m_frame.writeIndex ^ 1u];

      barriers[barrierCount++] = imageBarrier(read, vk::PipelineStageFlagBits2::eNone, vk::AccessFlagBits2::eNone,
                                              fragmentStage, vk::AccessFlagBits2::eShaderSampledRead,
                                              vk::ImageLayout::eUndefined, vk::ImageLayout::eShaderReadOnlyOptimal);
      m_readImageReady = true;
    }

    commandBuffer->pipelineBarrier({
      .imageMemoryBarrierCount = barrierCount,
      .pImageMemoryBarriers = barriers.data()
    });

    // A fullscreen draw overwrites every pixel
    const vk::RenderingAttachmentInfo colorAttachment {
      .imageView = *m_views[m_frame.writeIndex],
      .imageLayout = vk::ImageLayout::eColorAttachmentOptimal,
      .resolveMode = vk::ResolveModeFlagBits::eNone,
      .loadOp = vk::AttachmentLoadOp::eDontCare,
      .storeOp = vk::AttachmentStoreOp::eStore
    };

    commandBuffer->beginRendering({
      .renderArea = { .offset = { 0, 0 }, .extent = m_extent },
      .layerCount = 1,
      .colorAttachmentCount = 1,
      .pColorAttachments = &colorAttachment
    });
  }

  void TemporalTarget::endRendering(const std::shared_ptr<CommandBuffer>& commandBuffer) const
  {
    commandBuffer->endRendering();

    const vk::ImageMemoryBarrier2 barrier = imageBarrier(
      *m_images[m_frame.writeIndex], attachmentStage, vk::AccessFlagBits2::eColorAttachmentWrite, fragmentStage,
      vk::AccessFlagBits2::eShaderSampledRead, vk::ImageLayout::eColorAttachmentOptimal,
      vk::ImageLayout::eShaderReadOnlyOptimal);

    commandBuffer->pipelineBarrier({ .imageMemoryBarrierCount = 1, .pImageMemoryBarriers = &barrier });
  }

} // namespace vke
