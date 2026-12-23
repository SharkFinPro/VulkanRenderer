#include "VelocityTarget.h"
#include "RenderTargetFormats.h"
#include "RenderTargetLayouts.h"
#include "components/commandBuffer/CommandBuffer.h"
#include "components/logicalDevice/LogicalDevice.h"
#include "components/physicalDevice/PhysicalDevice.h"
#include "utilities/Images.h"
#include <array>
#include <utility>

namespace vke {

  namespace {

    constexpr vk::PipelineStageFlags2 depthStages =
      vk::PipelineStageFlagBits2::eEarlyFragmentTests | vk::PipelineStageFlagBits2::eLateFragmentTests;

    constexpr vk::ClearValue clearVelocity = vk::ClearColorValue(0.0f, 0.0f, 0.0f, 0.0f);
    constexpr vk::ClearValue clearDepth = vk::ClearDepthStencilValue { .depth = 1.0f, .stencil = 0 };

    [[nodiscard]] vk::ImageMemoryBarrier2 imageBarrier(const vk::Image image,
                                                       const vk::ImageAspectFlags aspectMask,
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
          .aspectMask = aspectMask,
          .baseMipLevel = 0,
          .levelCount = 1,
          .baseArrayLayer = 0,
          .layerCount = 1
        }
      };
    }

    void barrier(const std::shared_ptr<CommandBuffer>& commandBuffer,
                 const std::array<vk::ImageMemoryBarrier2, 2>& barriers)
    {
      commandBuffer->pipelineBarrier({
        .imageMemoryBarrierCount = static_cast<uint32_t>(barriers.size()),
        .pImageMemoryBarriers = barriers.data()
      });
    }

    [[nodiscard]] std::pair<vk::raii::Image, vk::raii::DeviceMemory> createAttachmentImage(
      const std::shared_ptr<LogicalDevice>& logicalDevice,
      const vk::Extent2D extent,
      const vk::Format format,
      const vk::ImageUsageFlags attachmentUsage)
    {
      return Images::createImage(
        logicalDevice,
        {
          .extent = { .width = extent.width, .height = extent.height, .depth = 1 },
          .mipLevels = 1,
          .numSamples = vk::SampleCountFlagBits::e1,
          .format = format,
          .tiling = vk::ImageTiling::eOptimal,
          .usage = attachmentUsage | vk::ImageUsageFlagBits::eSampled,
          .imageType = vk::ImageType::e2D,
          .layerCount = 1,
          .properties = vk::MemoryPropertyFlagBits::eDeviceLocal
        });
    }

  } // namespace

  VelocityTarget::VelocityTarget(const std::shared_ptr<LogicalDevice>& logicalDevice,
                                 const RenderTargetLayouts& layouts,
                                 const vk::Extent2D viewExtent)
    : m_extent(viewExtent)
  {
    createImages(logicalDevice);

    createDescriptorSet(logicalDevice, layouts);
  }

  void VelocityTarget::createImages(const std::shared_ptr<LogicalDevice>& logicalDevice)
  {
    const vk::Format depthFormat = logicalDevice->getPhysicalDevice()->findDepthFormat();

    m_depthAspectMask = Images::hasStencilComponent(depthFormat)
      ? vk::ImageAspectFlagBits::eDepth | vk::ImageAspectFlagBits::eStencil
      : vk::ImageAspectFlags(vk::ImageAspectFlagBits::eDepth);

    auto [velocityImage, velocityMemory] =
      createAttachmentImage(logicalDevice, m_extent, velocityFormat, vk::ImageUsageFlagBits::eColorAttachment);
    auto [depthImage, depthMemory] =
      createAttachmentImage(logicalDevice, m_extent, depthFormat, vk::ImageUsageFlagBits::eDepthStencilAttachment);

    m_velocityImage = std::move(velocityImage);
    m_velocityMemory = std::move(velocityMemory);
    m_depthImage = std::move(depthImage);
    m_depthMemory = std::move(depthMemory);

    m_velocityView = Images::createImageView(logicalDevice, *m_velocityImage, velocityFormat,
                                             vk::ImageAspectFlagBits::eColor, 1, vk::ImageViewType::e2D, 1);

    // The depth aspect alone, which both the attachment and the sampler use
    m_depthView = Images::createImageView(logicalDevice, *m_depthImage, depthFormat, vk::ImageAspectFlagBits::eDepth,
                                          1, vk::ImageViewType::e2D, 1);

    logicalDevice->setObjectName(*m_velocityImage, "velocity");
    logicalDevice->setObjectName(*m_depthImage, "velocityDepth");
  }

  void VelocityTarget::createDescriptorSet(const std::shared_ptr<LogicalDevice>& logicalDevice,
                                           const RenderTargetLayouts& layouts)
  {
    const vk::DescriptorPoolSize poolSize { vk::DescriptorType::eCombinedImageSampler, 2 };
    m_descriptorPool = logicalDevice->createDescriptorPool({ .maxSets = 1, .poolSizeCount = 1, .pPoolSizes = &poolSize });

    const vk::DescriptorSetLayout setLayout = layouts.getVelocityImagesDescriptorSetLayout();

    auto sets = logicalDevice->allocateDescriptorSets({
      .descriptorPool = *m_descriptorPool,
      .descriptorSetCount = 1,
      .pSetLayouts = &setLayout
    });

    // The pool frees its set, so the handle is kept without its RAII owner
    m_descriptorSet = sets.front().release();
    // Nearest, since velocities and depths are not values a filter can blend
    const std::array imageInfos {
      vk::DescriptorImageInfo {
        .sampler = layouts.getMaskSampler(),
        .imageView = *m_velocityView,
        .imageLayout = vk::ImageLayout::eShaderReadOnlyOptimal
      },
      vk::DescriptorImageInfo {
        .sampler = layouts.getMaskSampler(),
        .imageView = *m_depthView,
        .imageLayout = vk::ImageLayout::eDepthStencilReadOnlyOptimal
      }
    };

    const std::array writes {
      vk::WriteDescriptorSet {
        .dstSet = m_descriptorSet,
        .dstBinding = 0,
        .descriptorCount = 1,
        .descriptorType = vk::DescriptorType::eCombinedImageSampler,
        .pImageInfo = &imageInfos[0]
      },
      vk::WriteDescriptorSet {
        .dstSet = m_descriptorSet,
        .dstBinding = 1,
        .descriptorCount = 1,
        .descriptorType = vk::DescriptorType::eCombinedImageSampler,
        .pImageInfo = &imageInfos[1]
      }
    };

    logicalDevice->updateDescriptorSets(writes);
  }

  vk::Extent2D VelocityTarget::getExtent() const
  {
    return m_extent;
  }

  vk::DescriptorSet VelocityTarget::getDescriptorSet() const
  {
    return m_descriptorSet;
  }

  vk::ImageView VelocityTarget::getDepthImageView() const
  {
    return *m_depthView;
  }

  MotionHistory& VelocityTarget::getMotionHistory()
  {
    return m_motionHistory;
  }

  void VelocityTarget::beginRendering(const std::shared_ptr<CommandBuffer>& commandBuffer) const
  {
    // Last sampled by a fragment or compute shader, in the previous frame or earlier in this one; both are cleared, so
    // their old contents are discarded
    constexpr auto lastRead = vk::PipelineStageFlagBits2::eFragmentShader | vk::PipelineStageFlagBits2::eComputeShader;

    barrier(commandBuffer, {{
      imageBarrier(*m_velocityImage, vk::ImageAspectFlagBits::eColor, lastRead, vk::AccessFlagBits2::eNone,
                   vk::PipelineStageFlagBits2::eColorAttachmentOutput, vk::AccessFlagBits2::eColorAttachmentWrite,
                   vk::ImageLayout::eUndefined, vk::ImageLayout::eColorAttachmentOptimal),
      imageBarrier(*m_depthImage, m_depthAspectMask, lastRead, vk::AccessFlagBits2::eNone, depthStages,
                   vk::AccessFlagBits2::eDepthStencilAttachmentRead | vk::AccessFlagBits2::eDepthStencilAttachmentWrite,
                   vk::ImageLayout::eUndefined, vk::ImageLayout::eDepthStencilAttachmentOptimal)
    }});

    const vk::RenderingAttachmentInfo colorAttachment {
      .imageView = *m_velocityView,
      .imageLayout = vk::ImageLayout::eColorAttachmentOptimal,
      .resolveMode = vk::ResolveModeFlagBits::eNone,
      .loadOp = vk::AttachmentLoadOp::eClear,
      .storeOp = vk::AttachmentStoreOp::eStore,
      .clearValue = clearVelocity
    };

    const vk::RenderingAttachmentInfo depthAttachment {
      .imageView = *m_depthView,
      .imageLayout = vk::ImageLayout::eDepthStencilAttachmentOptimal,
      .resolveMode = vk::ResolveModeFlagBits::eNone,
      .loadOp = vk::AttachmentLoadOp::eClear,
      .storeOp = vk::AttachmentStoreOp::eStore,
      .clearValue = clearDepth
    };

    commandBuffer->beginRendering({
      .renderArea = { .offset = { 0, 0 }, .extent = m_extent },
      .layerCount = 1,
      .colorAttachmentCount = 1,
      .pColorAttachments = &colorAttachment,
      .pDepthAttachment = &depthAttachment
    });
  }

  void VelocityTarget::endRendering(const std::shared_ptr<CommandBuffer>& commandBuffer) const
  {
    commandBuffer->endRendering();

    constexpr auto sampled = vk::PipelineStageFlagBits2::eFragmentShader | vk::PipelineStageFlagBits2::eComputeShader;

    barrier(commandBuffer, {{
      imageBarrier(*m_velocityImage, vk::ImageAspectFlagBits::eColor,
                   vk::PipelineStageFlagBits2::eColorAttachmentOutput, vk::AccessFlagBits2::eColorAttachmentWrite,
                   sampled, vk::AccessFlagBits2::eShaderSampledRead,
                   vk::ImageLayout::eColorAttachmentOptimal, vk::ImageLayout::eShaderReadOnlyOptimal),
      imageBarrier(*m_depthImage, m_depthAspectMask, depthStages, vk::AccessFlagBits2::eDepthStencilAttachmentWrite,
                   sampled, vk::AccessFlagBits2::eShaderSampledRead, vk::ImageLayout::eDepthStencilAttachmentOptimal,
                   vk::ImageLayout::eDepthStencilReadOnlyOptimal)
    }});
  }

} // namespace vke
