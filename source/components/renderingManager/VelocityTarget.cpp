#include "VelocityTarget.h"
#include "AttachmentImages.h"
#include "RenderTargetFormats.h"
#include "RenderTargetLayouts.h"
#include "components/commandBuffer/CommandBuffer.h"
#include "components/logicalDevice/LogicalDevice.h"
#include "components/physicalDevice/PhysicalDevice.h"
#include "utilities/Images.h"
#include <array>

namespace vke {

  namespace {

    constexpr vk::PipelineStageFlags2 depthStages =
      vk::PipelineStageFlagBits2::eEarlyFragmentTests | vk::PipelineStageFlagBits2::eLateFragmentTests;

    constexpr vk::ClearValue clearVelocity = vk::ClearColorValue(0.0f, 0.0f, 0.0f, 0.0f);
    constexpr vk::ClearValue clearDepth = vk::ClearDepthStencilValue { .depth = 1.0f, .stencil = 0 };

    void barrier(const std::shared_ptr<CommandBuffer>& commandBuffer,
                 const std::array<vk::ImageMemoryBarrier2, 2>& barriers)
    {
      commandBuffer->pipelineBarrier({
        .imageMemoryBarrierCount = static_cast<uint32_t>(barriers.size()),
        .pImageMemoryBarriers = barriers.data()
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
      createSampledAttachmentImage(logicalDevice, m_extent, velocityFormat, vk::ImageUsageFlagBits::eColorAttachment);
    auto [depthImage, depthMemory] = createSampledAttachmentImage(logicalDevice, m_extent, depthFormat,
                                                                  vk::ImageUsageFlagBits::eDepthStencilAttachment);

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
    discard(commandBuffer);

    beginPass(commandBuffer, vk::AttachmentLoadOp::eClear);
  }

  void VelocityTarget::discard(const std::shared_ptr<CommandBuffer>& commandBuffer) const
  {
    // Last sampled by a fragment or compute shader, in the previous frame or earlier in this one; the old contents are
    // discarded, since the pass that follows clears them
    constexpr auto lastRead = vk::PipelineStageFlagBits2::eFragmentShader | vk::PipelineStageFlagBits2::eComputeShader;

    barrier(commandBuffer, {{
      attachmentBarrier(*m_velocityImage, vk::ImageAspectFlagBits::eColor, { lastRead, vk::AccessFlagBits2::eNone },
                        { vk::PipelineStageFlagBits2::eColorAttachmentOutput,
                          vk::AccessFlagBits2::eColorAttachmentWrite },
                        { vk::ImageLayout::eUndefined, vk::ImageLayout::eColorAttachmentOptimal }),
      attachmentBarrier(*m_depthImage, m_depthAspectMask, { lastRead, vk::AccessFlagBits2::eNone },
                        { depthStages, vk::AccessFlagBits2::eDepthStencilAttachmentRead |
                                       vk::AccessFlagBits2::eDepthStencilAttachmentWrite },
                        { vk::ImageLayout::eUndefined, vk::ImageLayout::eDepthStencilAttachmentOptimal })
    }});
  }

  void VelocityTarget::beginPass(const std::shared_ptr<CommandBuffer>& commandBuffer,
                                 const vk::AttachmentLoadOp loadOp) const
  {
    const vk::RenderingAttachmentInfo colorAttachment = velocityAttachment(loadOp);
    const vk::RenderingAttachmentInfo depth = depthAttachment(loadOp);

    commandBuffer->beginRendering({
      .renderArea = { .offset = { 0, 0 }, .extent = m_extent },
      .layerCount = 1,
      .colorAttachmentCount = 1,
      .pColorAttachments = &colorAttachment,
      .pDepthAttachment = &depth
    });
  }

  void VelocityTarget::readDepth(const std::shared_ptr<CommandBuffer>& commandBuffer) const
  {
    constexpr auto sampled = vk::PipelineStageFlagBits2::eFragmentShader | vk::PipelineStageFlagBits2::eComputeShader;

    const vk::ImageMemoryBarrier2 depthBarrier = attachmentBarrier(
      *m_depthImage, m_depthAspectMask, { depthStages, vk::AccessFlagBits2::eDepthStencilAttachmentWrite },
      { sampled, vk::AccessFlagBits2::eShaderSampledRead },
      { vk::ImageLayout::eDepthStencilAttachmentOptimal, vk::ImageLayout::eDepthStencilReadOnlyOptimal });

    commandBuffer->pipelineBarrier({ .imageMemoryBarrierCount = 1, .pImageMemoryBarriers = &depthBarrier });
  }

  void VelocityTarget::resumeRendering(const std::shared_ptr<CommandBuffer>& commandBuffer) const
  {
    // The velocity follows the G-buffer pass's writes. The depth was only read since readDepth, so the layout change
    // needs no more than to wait for those shaders, which also orders it after readDepth's own change.
    constexpr auto sampled = vk::PipelineStageFlagBits2::eFragmentShader | vk::PipelineStageFlagBits2::eComputeShader;

    barrier(commandBuffer, {{
      attachmentBarrier(*m_velocityImage, vk::ImageAspectFlagBits::eColor,
                        { vk::PipelineStageFlagBits2::eColorAttachmentOutput,
                          vk::AccessFlagBits2::eColorAttachmentWrite },
                        { vk::PipelineStageFlagBits2::eColorAttachmentOutput,
                          vk::AccessFlagBits2::eColorAttachmentRead | vk::AccessFlagBits2::eColorAttachmentWrite },
                        { vk::ImageLayout::eColorAttachmentOptimal, vk::ImageLayout::eColorAttachmentOptimal }),
      attachmentBarrier(*m_depthImage, m_depthAspectMask, { sampled, vk::AccessFlagBits2::eNone },
                        { depthStages, vk::AccessFlagBits2::eDepthStencilAttachmentRead |
                                       vk::AccessFlagBits2::eDepthStencilAttachmentWrite },
                        { vk::ImageLayout::eDepthStencilReadOnlyOptimal,
                          vk::ImageLayout::eDepthStencilAttachmentOptimal })
    }});

    beginPass(commandBuffer, vk::AttachmentLoadOp::eLoad);
  }

  void VelocityTarget::endRendering(const std::shared_ptr<CommandBuffer>& commandBuffer) const
  {
    commandBuffer->endRendering();

    constexpr auto sampled = vk::PipelineStageFlagBits2::eFragmentShader | vk::PipelineStageFlagBits2::eComputeShader;

    barrier(commandBuffer, {{
      attachmentBarrier(*m_velocityImage, vk::ImageAspectFlagBits::eColor,
                        { vk::PipelineStageFlagBits2::eColorAttachmentOutput,
                          vk::AccessFlagBits2::eColorAttachmentWrite },
                        { sampled, vk::AccessFlagBits2::eShaderSampledRead },
                        { vk::ImageLayout::eColorAttachmentOptimal, vk::ImageLayout::eShaderReadOnlyOptimal }),
      attachmentBarrier(*m_depthImage, m_depthAspectMask,
                        { depthStages, vk::AccessFlagBits2::eDepthStencilAttachmentWrite },
                        { sampled, vk::AccessFlagBits2::eShaderSampledRead },
                        { vk::ImageLayout::eDepthStencilAttachmentOptimal,
                          vk::ImageLayout::eDepthStencilReadOnlyOptimal })
    }});
  }

  vk::RenderingAttachmentInfo VelocityTarget::velocityAttachment(const vk::AttachmentLoadOp loadOp) const
  {
    return {
      .imageView = *m_velocityView,
      .imageLayout = vk::ImageLayout::eColorAttachmentOptimal,
      .resolveMode = vk::ResolveModeFlagBits::eNone,
      .loadOp = loadOp,
      .storeOp = vk::AttachmentStoreOp::eStore,
      .clearValue = clearVelocity
    };
  }

  vk::RenderingAttachmentInfo VelocityTarget::depthAttachment(const vk::AttachmentLoadOp loadOp) const
  {
    return {
      .imageView = *m_depthView,
      .imageLayout = vk::ImageLayout::eDepthStencilAttachmentOptimal,
      .resolveMode = vk::ResolveModeFlagBits::eNone,
      .loadOp = loadOp,
      .storeOp = vk::AttachmentStoreOp::eStore,
      .clearValue = clearDepth
    };
  }

} // namespace vke
