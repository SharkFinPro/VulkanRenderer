#include "RenderTarget.h"
#include "BloomTarget.h"
#include "FogTarget.h"
#include "GBufferTarget.h"
#include "ImageResource.h"
#include "RenderTargetFormats.h"
#include "RenderTargetLayouts.h"
#include "TemporalTarget.h"
#include "VelocityTarget.h"
#include "Exposure.h"
#include "components/commandBuffer/CommandBuffer.h"
#include "components/logicalDevice/LogicalDevice.h"
#include "components/physicalDevice/PhysicalDevice.h"
#include "utilities/Buffers.h"
#include "utilities/Images.h"
#include <stdexcept>
#include <utility>

namespace vke {

  namespace {

    // An attachment image whose contents the pass clears: UNDEFINED to ColorAttachmentOptimal
    vk::ImageMemoryBarrier2 colorAttachmentBarrier(const vk::Image image,
                                                   const vk::PipelineStageFlags2 srcStageMask)
    {
      return vk::ImageMemoryBarrier2 {
        .srcStageMask = srcStageMask,
        .srcAccessMask = vk::AccessFlagBits2::eColorAttachmentWrite,
        .dstStageMask = vk::PipelineStageFlagBits2::eColorAttachmentOutput,
        .dstAccessMask = vk::AccessFlagBits2::eColorAttachmentWrite,
        .oldLayout = vk::ImageLayout::eUndefined,
        .newLayout = vk::ImageLayout::eColorAttachmentOptimal,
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

    // A depth image the pass clears: UNDEFINED to DepthStencilAttachmentOptimal
    vk::ImageMemoryBarrier2 depthAttachmentBarrier(const vk::Image image,
                                                   const vk::ImageAspectFlags aspectMask)
    {
      constexpr vk::PipelineStageFlags2 depthStages =
        vk::PipelineStageFlagBits2::eEarlyFragmentTests | vk::PipelineStageFlagBits2::eLateFragmentTests;

      return vk::ImageMemoryBarrier2 {
        .srcStageMask = depthStages,
        .srcAccessMask = vk::AccessFlagBits2::eDepthStencilAttachmentWrite,
        .dstStageMask = depthStages,
        .dstAccessMask = vk::AccessFlagBits2::eDepthStencilAttachmentRead | vk::AccessFlagBits2::eDepthStencilAttachmentWrite,
        .oldLayout = vk::ImageLayout::eUndefined,
        .newLayout = vk::ImageLayout::eDepthStencilAttachmentOptimal,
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

    // A post pass destination: its old contents are discarded, and the pass that last read it (a fragment shader) has
    // finished by the time this one writes.
    vk::ImageMemoryBarrier2 postDestinationBarrier(const vk::Image image)
    {
      return vk::ImageMemoryBarrier2 {
        .srcStageMask = vk::PipelineStageFlagBits2::eFragmentShader,
        .srcAccessMask = vk::AccessFlagBits2::eNone,
        .dstStageMask = vk::PipelineStageFlagBits2::eColorAttachmentOutput,
        .dstAccessMask = vk::AccessFlagBits2::eColorAttachmentWrite,
        .oldLayout = vk::ImageLayout::eUndefined,
        .newLayout = vk::ImageLayout::eColorAttachmentOptimal,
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

    // A post pass output, written and now sampled: ColorAttachmentOptimal to ShaderReadOnlyOptimal
    vk::ImageMemoryBarrier2 postOutputBarrier(const vk::Image image)
    {
      return vk::ImageMemoryBarrier2 {
        .srcStageMask = vk::PipelineStageFlagBits2::eColorAttachmentOutput,
        .srcAccessMask = vk::AccessFlagBits2::eColorAttachmentWrite,
        .dstStageMask = vk::PipelineStageFlagBits2::eFragmentShader,
        .dstAccessMask = vk::AccessFlagBits2::eShaderSampledRead,
        .oldLayout = vk::ImageLayout::eColorAttachmentOptimal,
        .newLayout = vk::ImageLayout::eShaderReadOnlyOptimal,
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

    // The scene image, written as an attachment and now sampled by the post chain's fragment shaders and the exposure's
    // compute
    vk::ImageMemoryBarrier2 sceneOutputBarrier(const vk::Image image)
    {
      return vk::ImageMemoryBarrier2 {
        .srcStageMask = vk::PipelineStageFlagBits2::eColorAttachmentOutput,
        .srcAccessMask = vk::AccessFlagBits2::eColorAttachmentWrite,
        .dstStageMask = vk::PipelineStageFlagBits2::eFragmentShader | vk::PipelineStageFlagBits2::eComputeShader,
        .dstAccessMask = vk::AccessFlagBits2::eShaderSampledRead,
        .oldLayout = vk::ImageLayout::eColorAttachmentOptimal,
        .newLayout = vk::ImageLayout::eShaderReadOnlyOptimal,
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

    // Writes a combined image sampler set, one frame's image per set
    void writeSampledImageSets(const DescriptorSet& descriptorSet,
                               const std::vector<ImageResource>& images)
    {
      descriptorSet.updateDescriptorSets([&images](const vk::DescriptorSet set, const size_t frame)
      {
        return vk::WriteDescriptorSet {
          .dstSet = set,
          .dstBinding = 0,
          .dstArrayElement = 0,
          .descriptorCount = 1,
          .descriptorType = vk::DescriptorType::eCombinedImageSampler,
          .pImageInfo = &images.at(frame).getDescriptorImageInfo()
        };
      });
    }

    // Depth, plus stencil when the format has it
    vk::ImageAspectFlags depthAspectMask(const vk::Format format)
    {
      return Images::hasStencilComponent(format)
        ? vk::ImageAspectFlagBits::eDepth | vk::ImageAspectFlagBits::eStencil
        : vk::ImageAspectFlags(vk::ImageAspectFlagBits::eDepth);
    }

  } // namespace

  RenderTarget::RenderTarget(std::shared_ptr<LogicalDevice> logicalDevice,
                             const vk::CommandPool commandPool,
                             std::shared_ptr<const RenderTargetLayouts> layouts)
    : m_logicalDevice(std::move(logicalDevice)), m_commandPool(commandPool), m_layouts(std::move(layouts)),
      m_depthAspectMask(depthAspectMask(m_logicalDevice->getPhysicalDevice()->findDepthFormat()))
  {
    createDescriptorPool();

    createOffscreenImageDescriptorSet();

    createPostImageDescriptorSets();

    createImGuiImageDescriptorSet();

    createOutlineMaskDescriptorSet();

    createRayTracingImagesDescriptorSet();

    if (m_logicalDevice->getPhysicalDevice()->supportsRayTracing())
    {
      createRayTracingOutputDescriptorSet();
    }

    createExposureBuffers();

    createExposureDescriptorSet();
  }

  ImageResource& RenderTarget::getOffscreenResolveImageResource(const uint32_t currentFrame)
  {
    return m_offscreenResolveImageResources.at(currentFrame);
  }

  ImageResource& RenderTarget::getDisplayImageResource(const uint32_t currentFrame)
  {
    return m_displayImageResources.at(currentFrame);
  }

  ImageResource& RenderTarget::getOffscreenRayTracingImageResource(const uint32_t currentFrame)
  {
    return m_offscreenRayTracingImageResources.at(currentFrame);
  }

  ImageResource& RenderTarget::getOffscreenRayTracingDepthImageResource(const uint32_t currentFrame)
  {
    return m_offscreenRayTracingDepthImageResources.at(currentFrame);
  }

  ImageResource& RenderTarget::getMousePickingColorImageResource(const uint32_t currentFrame)
  {
    return m_mousePickingColorImageResources.at(currentFrame);
  }

  vk::DescriptorSet RenderTarget::getOffscreenImageDescriptorSet(const uint32_t currentFrame) const
  {
    return m_offscreenImageDescriptorSet->getDescriptorSet(currentFrame);
  }

  vk::DescriptorSet RenderTarget::getPostSourceDescriptorSet(const PostImage image,
                                                             const uint32_t currentFrame) const
  {
    switch (image)
    {
      case PostImage::scene: return m_sceneImageDescriptorSet->getDescriptorSet(currentFrame);
      case PostImage::pingPong: return m_pingPongImageDescriptorSet->getDescriptorSet(currentFrame);
      case PostImage::temporal:
        if (!m_temporalTarget)
        {
          throw std::logic_error("a view with no temporal history has no temporal image to read");
        }

        return m_temporalTarget->getResultDescriptorSet();
      case PostImage::display:
      case PostImage::none: break;
    }

    return m_offscreenImageDescriptorSet->getDescriptorSet(currentFrame);
  }

  vk::DescriptorSet RenderTarget::getImGuiImageDescriptorSet(const uint32_t currentFrame) const
  {
    return m_imGuiImageDescriptorSet->getDescriptorSet(currentFrame);
  }

  vk::DescriptorSet RenderTarget::getOutlineMaskDescriptorSet(const uint32_t currentFrame) const
  {
    return m_outlineMaskDescriptorSet->getDescriptorSet(currentFrame);
  }

  vk::DescriptorSet RenderTarget::getRayTracingImagesDescriptorSet(const uint32_t currentFrame) const
  {
    return m_rayTracingImagesDescriptorSet->getDescriptorSet(currentFrame);
  }

  vk::DescriptorSet RenderTarget::getRayTracingOutputDescriptorSet(const uint32_t currentFrame) const
  {
    return m_rayTracingOutputDescriptorSet->getDescriptorSet(currentFrame);
  }

  vk::DescriptorSet RenderTarget::getExposureDescriptorSet(const uint32_t currentFrame) const
  {
    return m_exposureDescriptorSet->getDescriptorSet(currentFrame);
  }

  bool RenderTarget::zeroExposureBuffers(const std::shared_ptr<CommandBuffer>& commandBuffer)
  {
    if (m_exposureBuffersZeroed)
    {
      return false;
    }

    // Earlier frames' computes may have read the buffers, and the tonemap pass reads the exposure one (manual frames
    // bind it too); the writes wait for them (execution only, since reads need no availability)
    const vk::MemoryBarrier2 readsDone {
      .srcStageMask = vk::PipelineStageFlagBits2::eFragmentShader | vk::PipelineStageFlagBits2::eComputeShader,
      .srcAccessMask = vk::AccessFlagBits2::eNone,
      .dstStageMask = vk::PipelineStageFlagBits2::eAllTransfer,
      .dstAccessMask = vk::AccessFlagBits2::eTransferWrite
    };

    commandBuffer->pipelineBarrier({ .memoryBarrierCount = 1, .pMemoryBarriers = &readsDone });

    constexpr std::array<uint32_t, s_exposureHistogramBins> emptyHistogram {};
    constexpr ExposureState unmeasured {};

    commandBuffer->updateBuffer(*m_histogramBuffer, 0, sizeof(emptyHistogram), emptyHistogram.data());
    commandBuffer->updateBuffer(*m_exposureBuffer, 0, sizeof(unmeasured), &unmeasured);

    m_exposureBuffersZeroed = true;

    return true;
  }

  vk::Extent2D RenderTarget::getExtent() const
  {
    return m_extent;
  }

  void RenderTarget::keepImage(const uint32_t slot,
                               const vk::Extent2D shownExtent)
  {
    m_keptImage = slot;
    m_keptShownExtent = shownExtent;
  }

  std::optional<uint32_t> RenderTarget::getKeptImage(const vk::Extent2D shownExtent) const
  {
    return m_keptShownExtent == shownExtent ? m_keptImage : std::nullopt;
  }

  void RenderTarget::restartExposure()
  {
    m_exposureBuffersZeroed = false;
  }

  void RenderTarget::setBloomWanted(const bool wanted)
  {
    if (!wanted)
    {
      if (m_bloomTarget)
      {
        // Copied rather than moved, so the target still holds it if retire throws
        m_logicalDevice->retire(m_bloomTarget);
        m_bloomTarget.reset();
      }

      return;
    }

    if (!m_bloomTarget)
    {
      m_bloomTarget = std::make_shared<BloomTarget>(m_logicalDevice, *m_layouts, m_extent);
    }
  }

  const BloomTarget* RenderTarget::getBloomTarget() const
  {
    return m_bloomTarget.get();
  }

  void RenderTarget::setVelocityWanted(const bool wanted)
  {
    if (!wanted)
    {
      if (m_velocityTarget)
      {
        // Copied rather than moved, so the target still holds it if retire throws
        m_logicalDevice->retire(m_velocityTarget);
        m_velocityTarget.reset();
      }

      return;
    }

    if (!m_velocityTarget)
    {
      m_velocityTarget = std::make_shared<VelocityTarget>(m_logicalDevice, *m_layouts, m_extent);
    }
  }

  VelocityTarget* RenderTarget::getVelocityTarget() const
  {
    return m_velocityTarget.get();
  }

  void RenderTarget::setGBufferWanted(const bool wanted)
  {
    if (!wanted)
    {
      if (m_gbufferTarget)
      {
        // Copied rather than moved, so the target still holds it if retire throws
        m_logicalDevice->retire(m_gbufferTarget);
        m_gbufferTarget.reset();
      }

      return;
    }

    if (!m_gbufferTarget)
    {
      m_gbufferTarget = std::make_shared<GBufferTarget>(m_logicalDevice, *m_layouts, *m_velocityTarget);
    }
  }

  const GBufferTarget* RenderTarget::getGBufferTarget() const
  {
    return m_gbufferTarget.get();
  }

  void RenderTarget::setTemporalWanted(const bool wanted)
  {
    if (!wanted)
    {
      if (m_temporalTarget)
      {
        // Copied rather than moved, so the target still holds it if retire throws
        m_logicalDevice->retire(m_temporalTarget);
        m_temporalTarget.reset();
      }

      return;
    }

    if (!m_temporalTarget)
    {
      m_temporalTarget = std::make_shared<TemporalTarget>(m_logicalDevice, *m_layouts, m_extent);
    }
  }

  TemporalTarget* RenderTarget::getTemporalTarget() const
  {
    return m_temporalTarget.get();
  }

  void RenderTarget::setFogWanted(const bool wanted,
                                  const FogDetail detail)
  {
    if (m_fogTarget && (!wanted || m_fogTarget->getGrid() != fogGrid(m_extent.width, m_extent.height, detail)))
    {
      // Copied rather than moved, so the target still holds it if retire throws
      m_logicalDevice->retire(m_fogTarget);
      m_fogTarget.reset();
    }

    if (wanted && !m_fogTarget)
    {
      m_fogTarget = std::make_shared<FogTarget>(m_logicalDevice, *m_layouts, m_extent,
                                                m_velocityTarget->getDepthImageView(), detail);
    }
  }

  FogTarget* RenderTarget::getFogTarget() const
  {
    return m_fogTarget.get();
  }

  void RenderTarget::setDebugView(const PostDebugView debugView)
  {
    m_debugView = debugView;
  }

  PostDebugView RenderTarget::getDebugView() const
  {
    return m_debugView;
  }

  void RenderTarget::setDeferred(const bool deferred)
  {
    m_deferred = deferred;
  }

  bool RenderTarget::isDeferred() const
  {
    return m_deferred;
  }

  void RenderTarget::resetOptionalTargets()
  {
    m_bloomTarget.reset();
    m_gbufferTarget.reset();
    m_velocityTarget.reset();
    m_temporalTarget.reset();
    m_fogTarget.reset();
  }

  void RenderTarget::recreateImageResources(const vk::Extent2D extent,
                                            const MemoryRecovery recovery)
  {
    destroyImageResources();

    try
    {
      createImageResources(extent, recovery);
    }
    catch (...)
    {
      destroyImageResources();
      throw;
    }

    // Last, since a target with an extent is rendered
    m_extent = extent;
  }

  void RenderTarget::destroyImageResources()
  {
    // The target has no frames in flight, so nothing needs retiring
    resetOptionalTargets();

    m_offscreenColorImageResources.clear();
    m_offscreenDepthImageResources.clear();
    m_offscreenResolveImageResources.clear();
    m_pingPongImageResources.clear();
    m_displayImageResources.clear();

    m_offscreenRayTracingImageResources.clear();
    m_offscreenRayTracingDepthImageResources.clear();

    m_mousePickingColorImageResources.clear();
    m_mousePickingDepthImageResources.clear();

    m_outlineMaskImageResources.clear();

    m_keptImage.reset();
    m_extent = vk::Extent2D {};
  }

  void RenderTarget::createImageResources(const vk::Extent2D extent,
                                          const MemoryRecovery recovery)
  {
    const auto physicalDevice = m_logicalDevice->getPhysicalDevice();

    if (physicalDevice->supportsRayTracing())
    {
      createRayTracingImageResources(extent, recovery);
    }

    createOffscreenImageResources(extent, recovery);
    createPostImageResources(extent, recovery);
    createMousePickingImageResources(extent, recovery);
    createOutlineMaskImageResources(extent, recovery);

    updateOffscreenImageDescriptorSets();

    updateExposureDescriptorSets();

    updateOutlineMaskDescriptorSets();

    if (physicalDevice->supportsRayTracing())
    {
      updateRayTracingImagesDescriptorSets();

      updateRayTracingOutputDescriptorSets();
    }
  }

  void RenderTarget::updateOutlineMaskDescriptorSets()
  {
    m_outlineMaskImageInfos.clear();
    for (const auto& maskImageResource : m_outlineMaskImageResources)
    {
      m_outlineMaskImageInfos.push_back({
        .sampler = m_layouts->getMaskSampler(),
        .imageView = maskImageResource.getImageView(),
        .imageLayout = vk::ImageLayout::eShaderReadOnlyOptimal
      });
    }

    m_outlineMaskDescriptorSet->updateDescriptorSets([this](const vk::DescriptorSet descriptorSet, const size_t frame)
    {
      std::vector<vk::WriteDescriptorSet> descriptorWrites {{
        {
          .dstSet = descriptorSet,
          .dstBinding = 0,
          .dstArrayElement = 0,
          .descriptorCount = 1,
          .descriptorType = vk::DescriptorType::eCombinedImageSampler,
          .pImageInfo = &m_outlineMaskImageInfos.at(frame)
        }
      }};

      return descriptorWrites;
    });
  }

  void RenderTarget::updateRayTracingImagesDescriptorSets()
  {
    m_rayTracingImageInfos.clear();
    for (size_t frame = 0; frame < m_offscreenRayTracingImageResources.size(); ++frame)
    {
      m_rayTracingImageInfos.push_back({{
        {
          .sampler = m_layouts->getMaskSampler(),
          .imageView = m_offscreenRayTracingImageResources.at(frame).getImageView(),
          .imageLayout = vk::ImageLayout::eGeneral
        },
        {
          .sampler = m_layouts->getMaskSampler(),
          .imageView = m_offscreenRayTracingDepthImageResources.at(frame).getImageView(),
          .imageLayout = vk::ImageLayout::eGeneral
        }
      }});
    }

    m_rayTracingImagesDescriptorSet->updateDescriptorSets([this](const vk::DescriptorSet descriptorSet, const size_t frame)
    {
      std::vector<vk::WriteDescriptorSet> descriptorWrites {{
        {
          .dstSet = descriptorSet,
          .dstBinding = 0,
          .dstArrayElement = 0,
          .descriptorCount = static_cast<uint32_t>(m_rayTracingImageInfos.at(frame).size()),
          .descriptorType = vk::DescriptorType::eCombinedImageSampler,
          .pImageInfo = m_rayTracingImageInfos.at(frame).data()
        }
      }};

      return descriptorWrites;
    });
  }

  void RenderTarget::updateRayTracingOutputDescriptorSets()
  {
    m_rayTracingOutputDescriptorSet->updateDescriptorSets([this](const vk::DescriptorSet descriptorSet, const size_t frame)
    {
      const std::array descriptorWrites {
        vk::WriteDescriptorSet {
          .dstSet = descriptorSet,
          .dstBinding = 0,
          .descriptorCount = 1,
          .descriptorType = vk::DescriptorType::eStorageImage,
          .pImageInfo = &m_offscreenRayTracingImageResources.at(frame).getDescriptorImageInfo()
        },
        vk::WriteDescriptorSet {
          .dstSet = descriptorSet,
          .dstBinding = 1,
          .descriptorCount = 1,
          .descriptorType = vk::DescriptorType::eStorageImage,
          .pImageInfo = &m_offscreenRayTracingDepthImageResources.at(frame).getDescriptorImageInfo()
        }
      };

      return descriptorWrites;
    });
  }

  void RenderTarget::beginOffscreenRendering(const std::shared_ptr<CommandBuffer>& commandBuffer,
                                             const uint32_t currentFrame) const
  {
    // Without multisampling the pass draws into the resolve image, which the color barrier already covers
    clearSceneAttachments(commandBuffer, currentFrame,
                          isMultisampled() ? std::optional(resolveDiscardBarrier(currentFrame)) : std::nullopt);

    beginScenePass(commandBuffer, currentFrame, { .loadOp = vk::AttachmentLoadOp::eClear,
                                                  .depthStoreOp = vk::AttachmentStoreOp::eDontCare,
                                                  .resolves = true });
  }

  void RenderTarget::beginOpaqueRendering(const std::shared_ptr<CommandBuffer>& commandBuffer,
                                          const uint32_t currentFrame) const
  {
    clearSceneAttachments(commandBuffer, currentFrame, std::nullopt);

    beginScenePass(commandBuffer, currentFrame, { .loadOp = vk::AttachmentLoadOp::eClear,
                                                  .depthStoreOp = vk::AttachmentStoreOp::eStore,
                                                  .resolves = false });
  }

  void RenderTarget::resumeOffscreenRendering(const std::shared_ptr<CommandBuffer>& commandBuffer,
                                              const uint32_t currentFrame) const
  {
    constexpr vk::PipelineStageFlags2 depthStages =
      vk::PipelineStageFlagBits2::eEarlyFragmentTests | vk::PipelineStageFlagBits2::eLateFragmentTests;

    // What beginOpaqueRendering's pass stored is loaded again, in the layouts it left
    vk::ImageMemoryBarrier2 colorImageBarrier = colorAttachmentBarrier(
      sceneColorImage(currentFrame).getImage(), vk::PipelineStageFlagBits2::eColorAttachmentOutput);
    colorImageBarrier.dstAccessMask |= vk::AccessFlagBits2::eColorAttachmentRead;
    colorImageBarrier.oldLayout = vk::ImageLayout::eColorAttachmentOptimal;

    vk::ImageMemoryBarrier2 depthImageBarrier = depthAttachmentBarrier(
      m_offscreenDepthImageResources.at(currentFrame).getImage(), m_depthAspectMask);
    depthImageBarrier.srcStageMask = depthStages;
    depthImageBarrier.oldLayout = vk::ImageLayout::eDepthStencilAttachmentOptimal;

    const std::array imageMemoryBarriers {
      colorImageBarrier,
      depthImageBarrier,
      isMultisampled() ? resolveDiscardBarrier(currentFrame) : vk::ImageMemoryBarrier2 {}
    };

    commandBuffer->pipelineBarrier({
      .imageMemoryBarrierCount = isMultisampled() ? 3u : 2u,
      .pImageMemoryBarriers = imageMemoryBarriers.data()
    });

    beginScenePass(commandBuffer, currentFrame, { .loadOp = vk::AttachmentLoadOp::eLoad,
                                                  .depthStoreOp = vk::AttachmentStoreOp::eDontCare,
                                                  .resolves = true });
  }

  vk::ImageMemoryBarrier2 RenderTarget::resolveDiscardBarrier(const uint32_t currentFrame) const
  {
    // The resolve image was last sampled as SHADER_READ_ONLY_OPTIMAL (by the post chain's fragment shader and the
    // exposure's histogram compute shader), or is in its initial layout. Its contents are fully overwritten by the
    // resolve, so discard them.
    return {
      .srcStageMask = vk::PipelineStageFlagBits2::eFragmentShader | vk::PipelineStageFlagBits2::eComputeShader,
      .srcAccessMask = vk::AccessFlagBits2::eNone,
      .dstStageMask = vk::PipelineStageFlagBits2::eColorAttachmentOutput,
      .dstAccessMask = vk::AccessFlagBits2::eColorAttachmentWrite,
      .oldLayout = vk::ImageLayout::eUndefined,
      .newLayout = vk::ImageLayout::eColorAttachmentOptimal,
      .srcQueueFamilyIndex = vk::QueueFamilyIgnored,
      .dstQueueFamilyIndex = vk::QueueFamilyIgnored,
      .image = m_offscreenResolveImageResources.at(currentFrame).getImage(),
      .subresourceRange = {
        .aspectMask = vk::ImageAspectFlagBits::eColor,
        .baseMipLevel = 0,
        .levelCount = 1,
        .baseArrayLayer = 0,
        .layerCount = 1
      }
    };
  }

  void RenderTarget::clearSceneAttachments(const std::shared_ptr<CommandBuffer>& commandBuffer,
                                           const uint32_t currentFrame,
                                           const std::optional<vk::ImageMemoryBarrier2>& resolveImageBarrier) const
  {
    // The color and depth attachments are cleared, so their contents are discarded. A multisampled color image is never
    // read by a later frame; without multisampling it is the scene image, which the last frame sampled.
    const std::array imageMemoryBarriers {
      isMultisampled() ? colorAttachmentBarrier(sceneColorImage(currentFrame).getImage(),
                                                vk::PipelineStageFlagBits2::eColorAttachmentOutput)
                       : resolveDiscardBarrier(currentFrame),
      depthAttachmentBarrier(m_offscreenDepthImageResources.at(currentFrame).getImage(), m_depthAspectMask),
      resolveImageBarrier.value_or(vk::ImageMemoryBarrier2 {})
    };

    commandBuffer->pipelineBarrier({
      .imageMemoryBarrierCount = resolveImageBarrier ? 3u : 2u,
      .pImageMemoryBarriers = imageMemoryBarriers.data()
    });
  }

  void RenderTarget::beginScenePass(const std::shared_ptr<CommandBuffer>& commandBuffer,
                                    const uint32_t currentFrame,
                                    const ScenePass& pass) const
  {
    vk::RenderingAttachmentInfo colorRenderingAttachmentInfo {
      .imageView = sceneColorImage(currentFrame).getImageView(),
      .imageLayout = vk::ImageLayout::eColorAttachmentOptimal,
      .loadOp = pass.loadOp,
      .storeOp = vk::AttachmentStoreOp::eStore,
      .clearValue = s_clearColor
    };

    if (pass.resolves && isMultisampled())
    {
      colorRenderingAttachmentInfo.resolveMode = vk::ResolveModeFlagBits::eAverage;
      colorRenderingAttachmentInfo.resolveImageView = m_offscreenResolveImageResources.at(currentFrame).getImageView();
      colorRenderingAttachmentInfo.resolveImageLayout = vk::ImageLayout::eColorAttachmentOptimal;
    }

    vk::RenderingAttachmentInfo depthRenderingAttachmentInfo {
      .imageView = m_offscreenDepthImageResources.at(currentFrame).getImageView(),
      .imageLayout = vk::ImageLayout::eDepthStencilAttachmentOptimal,
      .loadOp = pass.loadOp,
      .storeOp = pass.depthStoreOp,
      .clearValue = s_clearDepth
    };

    const vk::RenderingInfo renderingInfo {
      .renderArea = {
        .offset = {0, 0},
        .extent = m_extent,
      },
      .layerCount = 1,
      .colorAttachmentCount = 1,
      .pColorAttachments = &colorRenderingAttachmentInfo,
      .pDepthAttachment = &depthRenderingAttachmentInfo,
    };

    commandBuffer->beginRendering(renderingInfo);
  }

  void RenderTarget::endOffscreenRendering(const std::shared_ptr<CommandBuffer>& commandBuffer,
                                           const uint32_t currentFrame) const
  {
    commandBuffer->endRendering();

    // Hand the resolved image over to the post chain, whose first pass samples it in the fragment shader, and to the
    // exposure measurement, which samples it in compute.
    const vk::ImageMemoryBarrier2 resolveImageBarrier =
      sceneOutputBarrier(m_offscreenResolveImageResources.at(currentFrame).getImage());

    const vk::DependencyInfo dependencyInfo {
      .imageMemoryBarrierCount = 1,
      .pImageMemoryBarriers = &resolveImageBarrier
    };

    commandBuffer->pipelineBarrier(dependencyInfo);
  }

  void RenderTarget::beginPostRendering(const std::shared_ptr<CommandBuffer>& commandBuffer,
                                        const uint32_t currentFrame,
                                        const PostImage destination) const
  {
    const ImageResource& image = getPostImageResource(destination, currentFrame);

    const vk::ImageMemoryBarrier2 imageBarrier = postDestinationBarrier(image.getImage());

    const vk::DependencyInfo dependencyInfo {
      .imageMemoryBarrierCount = 1,
      .pImageMemoryBarriers = &imageBarrier
    };

    commandBuffer->pipelineBarrier(dependencyInfo);

    // A fullscreen draw overwrites every pixel
    const vk::RenderingAttachmentInfo colorRenderingAttachmentInfo {
      .imageView = image.getImageView(),
      .imageLayout = vk::ImageLayout::eColorAttachmentOptimal,
      .resolveMode = vk::ResolveModeFlagBits::eNone,
      .loadOp = vk::AttachmentLoadOp::eDontCare,
      .storeOp = vk::AttachmentStoreOp::eStore
    };

    const vk::RenderingInfo renderingInfo {
      .renderArea = {
        .offset = {0, 0},
        .extent = m_extent,
      },
      .layerCount = 1,
      .colorAttachmentCount = 1,
      .pColorAttachments = &colorRenderingAttachmentInfo
    };

    commandBuffer->beginRendering(renderingInfo);
  }

  void RenderTarget::endPostRendering(const std::shared_ptr<CommandBuffer>& commandBuffer,
                                      const uint32_t currentFrame,
                                      const PostImage destination) const
  {
    commandBuffer->endRendering();

    const vk::ImageMemoryBarrier2 imageBarrier =
      postOutputBarrier(getPostImageResource(destination, currentFrame).getImage());

    const vk::DependencyInfo dependencyInfo {
      .imageMemoryBarrierCount = 1,
      .pImageMemoryBarriers = &imageBarrier
    };

    commandBuffer->pipelineBarrier(dependencyInfo);
  }

  void RenderTarget::beginMousePickingRendering(const std::shared_ptr<CommandBuffer>& commandBuffer,
                                                const uint32_t currentFrame) const
  {
    // The color image was last copied from by the readback; both images are cleared, so their contents are discarded.
    const vk::ImageMemoryBarrier2 colorImageBarrier = colorAttachmentBarrier(
      m_mousePickingColorImageResources.at(currentFrame).getImage(),
      vk::PipelineStageFlagBits2::eColorAttachmentOutput | vk::PipelineStageFlagBits2::eTransfer);

    const vk::ImageMemoryBarrier2 depthImageBarrier = depthAttachmentBarrier(
      m_mousePickingDepthImageResources.at(currentFrame).getImage(), m_depthAspectMask);

    const std::array imageMemoryBarriers { colorImageBarrier, depthImageBarrier };

    const vk::DependencyInfo dependencyInfo {
      .imageMemoryBarrierCount = static_cast<uint32_t>(imageMemoryBarriers.size()),
      .pImageMemoryBarriers = imageMemoryBarriers.data()
    };

    commandBuffer->pipelineBarrier(dependencyInfo);

    vk::RenderingAttachmentInfo colorRenderingAttachmentInfo {
      .imageView = m_mousePickingColorImageResources.at(currentFrame).getImageView(),
      .imageLayout = vk::ImageLayout::eColorAttachmentOptimal,
      .resolveMode = vk::ResolveModeFlagBits::eNone,
      .loadOp = vk::AttachmentLoadOp::eClear,
      .storeOp = vk::AttachmentStoreOp::eStore,
      .clearValue = s_clearMousePicking
    };

    vk::RenderingAttachmentInfo depthRenderingAttachmentInfo {
      .imageView = m_mousePickingDepthImageResources.at(currentFrame).getImageView(),
      .imageLayout = vk::ImageLayout::eDepthStencilAttachmentOptimal,
      .loadOp = vk::AttachmentLoadOp::eClear,
      .storeOp = vk::AttachmentStoreOp::eDontCare,
      .clearValue = s_clearDepth
    };

    const vk::RenderingInfo renderingInfo {
      .renderArea = {
        .offset = {0, 0},
        .extent = m_extent,
      },
      .layerCount = 1,
      .colorAttachmentCount = 1,
      .pColorAttachments = &colorRenderingAttachmentInfo,
      .pDepthAttachment = &depthRenderingAttachmentInfo,
    };

    commandBuffer->beginRendering(renderingInfo);
  }

  void RenderTarget::beginOutlineMaskRendering(const std::shared_ptr<CommandBuffer>& commandBuffer,
                                               const uint32_t currentFrame) const
  {
    // Last sampled by the composite pass; the clear discards the old contents.
    const vk::ImageMemoryBarrier2 maskImageBarrier {
      .srcStageMask = vk::PipelineStageFlagBits2::eFragmentShader,
      .srcAccessMask = vk::AccessFlagBits2::eNone,
      .dstStageMask = vk::PipelineStageFlagBits2::eColorAttachmentOutput,
      .dstAccessMask = vk::AccessFlagBits2::eColorAttachmentWrite,
      .oldLayout = vk::ImageLayout::eUndefined,
      .newLayout = vk::ImageLayout::eColorAttachmentOptimal,
      .srcQueueFamilyIndex = vk::QueueFamilyIgnored,
      .dstQueueFamilyIndex = vk::QueueFamilyIgnored,
      .image = m_outlineMaskImageResources.at(currentFrame).getImage(),
      .subresourceRange = {
        .aspectMask = vk::ImageAspectFlagBits::eColor,
        .baseMipLevel = 0,
        .levelCount = 1,
        .baseArrayLayer = 0,
        .layerCount = 1
      }
    };

    const vk::DependencyInfo dependencyInfo {
      .imageMemoryBarrierCount = 1,
      .pImageMemoryBarriers = &maskImageBarrier
    };

    commandBuffer->pipelineBarrier(dependencyInfo);

    vk::RenderingAttachmentInfo colorRenderingAttachmentInfo {
      .imageView = m_outlineMaskImageResources.at(currentFrame).getImageView(),
      .imageLayout = vk::ImageLayout::eColorAttachmentOptimal,
      .resolveMode = vk::ResolveModeFlagBits::eNone,
      .loadOp = vk::AttachmentLoadOp::eClear,
      .storeOp = vk::AttachmentStoreOp::eStore,
      .clearValue = s_clearMask
    };

    const vk::RenderingInfo renderingInfo {
      .renderArea = {
        .offset = {0, 0},
        .extent = m_extent,
      },
      .layerCount = 1,
      .colorAttachmentCount = 1,
      .pColorAttachments = &colorRenderingAttachmentInfo
    };

    commandBuffer->beginRendering(renderingInfo);
  }

  void RenderTarget::endOutlineMaskRendering(const std::shared_ptr<CommandBuffer>& commandBuffer,
                                             const uint32_t currentFrame) const
  {
    commandBuffer->endRendering();

    const vk::ImageMemoryBarrier2 maskImageBarrier {
      .srcStageMask = vk::PipelineStageFlagBits2::eColorAttachmentOutput,
      .srcAccessMask = vk::AccessFlagBits2::eColorAttachmentWrite,
      .dstStageMask = vk::PipelineStageFlagBits2::eFragmentShader,
      .dstAccessMask = vk::AccessFlagBits2::eShaderSampledRead,
      .oldLayout = vk::ImageLayout::eColorAttachmentOptimal,
      .newLayout = vk::ImageLayout::eShaderReadOnlyOptimal,
      .srcQueueFamilyIndex = vk::QueueFamilyIgnored,
      .dstQueueFamilyIndex = vk::QueueFamilyIgnored,
      .image = m_outlineMaskImageResources.at(currentFrame).getImage(),
      .subresourceRange = {
        .aspectMask = vk::ImageAspectFlagBits::eColor,
        .baseMipLevel = 0,
        .levelCount = 1,
        .baseArrayLayer = 0,
        .layerCount = 1
      }
    };

    const vk::DependencyInfo dependencyInfo {
      .imageMemoryBarrierCount = 1,
      .pImageMemoryBarriers = &maskImageBarrier
    };

    commandBuffer->pipelineBarrier(dependencyInfo);
  }

  void RenderTarget::beginRayTracingRendering(const std::shared_ptr<CommandBuffer>& commandBuffer,
                                              const uint32_t currentFrame,
                                              const vk::PipelineStageFlags2 writeStage) const
  {
    // The traced images were last sampled by the composite pass; the trace overwrites them.
    const auto toTraceTarget = [currentFrame, writeStage](const std::vector<ImageResource>& resources) {
      return vk::ImageMemoryBarrier2 {
        .srcStageMask = vk::PipelineStageFlagBits2::eFragmentShader,
        .srcAccessMask = vk::AccessFlagBits2::eNone,
        .dstStageMask = writeStage,
        .dstAccessMask = vk::AccessFlagBits2::eShaderWrite,
        .oldLayout = vk::ImageLayout::eUndefined,
        .newLayout = vk::ImageLayout::eGeneral,
        .srcQueueFamilyIndex = vk::QueueFamilyIgnored,
        .dstQueueFamilyIndex = vk::QueueFamilyIgnored,
        .image = resources.at(currentFrame).getImage(),
        .subresourceRange = {
          .aspectMask = vk::ImageAspectFlagBits::eColor,
          .baseMipLevel = 0,
          .levelCount = 1,
          .baseArrayLayer = 0,
          .layerCount = 1
        }
      };
    };

    const std::array imageMemoryBarriers {
      toTraceTarget(m_offscreenRayTracingImageResources),
      toTraceTarget(m_offscreenRayTracingDepthImageResources)
    };

    const vk::DependencyInfo dependencyInfo {
      .imageMemoryBarrierCount = static_cast<uint32_t>(imageMemoryBarriers.size()),
      .pImageMemoryBarriers = imageMemoryBarriers.data()
    };

    commandBuffer->pipelineBarrier(dependencyInfo);
  }

  void RenderTarget::endRayTracingRendering(const std::shared_ptr<CommandBuffer>& commandBuffer,
                                            const uint32_t currentFrame,
                                            const vk::PipelineStageFlags2 writeStage) const
  {
    const auto toSampled = [currentFrame, writeStage](const std::vector<ImageResource>& resources) {
      return vk::ImageMemoryBarrier2 {
        .srcStageMask = writeStage,
        .srcAccessMask = vk::AccessFlagBits2::eShaderWrite,
        .dstStageMask = vk::PipelineStageFlagBits2::eFragmentShader,
        .dstAccessMask = vk::AccessFlagBits2::eShaderSampledRead,
        .oldLayout = vk::ImageLayout::eGeneral,
        .newLayout = vk::ImageLayout::eGeneral,
        .srcQueueFamilyIndex = vk::QueueFamilyIgnored,
        .dstQueueFamilyIndex = vk::QueueFamilyIgnored,
        .image = resources.at(currentFrame).getImage(),
        .subresourceRange = {
          .aspectMask = vk::ImageAspectFlagBits::eColor,
          .baseMipLevel = 0,
          .levelCount = 1,
          .baseArrayLayer = 0,
          .layerCount = 1
        }
      };
    };

    const std::array imageMemoryBarriers {
      toSampled(m_offscreenRayTracingImageResources),
      toSampled(m_offscreenRayTracingDepthImageResources)
    };

    const vk::DependencyInfo dependencyInfo {
      .imageMemoryBarrierCount = static_cast<uint32_t>(imageMemoryBarriers.size()),
      .pImageMemoryBarriers = imageMemoryBarriers.data()
    };

    commandBuffer->pipelineBarrier(dependencyInfo);
  }

  void RenderTarget::createDescriptorPool()
  {
    const uint32_t frames = m_logicalDevice->getMaxFramesInFlight();

    // Per frame: the display image, the scene and ping-pong images, the mask and the two traced images sampled, the two
    // traced images as storage, the image ImGui samples, and the exposure set (the scene image sampled by compute and
    // two storage buffers)
    const std::array<vk::DescriptorPoolSize, 4> poolSizes {{
      { vk::DescriptorType::eCombinedImageSampler, frames * 7 },
      { vk::DescriptorType::eStorageImage, frames * 2 },
      { vk::DescriptorType::eSampledImage, frames },
      { vk::DescriptorType::eStorageBuffer, frames * 2 }
    }};

    const vk::DescriptorPoolCreateInfo poolCreateInfo {
      .maxSets = frames * 8,
      .poolSizeCount = static_cast<uint32_t>(poolSizes.size()),
      .pPoolSizes = poolSizes.data()
    };

    m_descriptorPool = m_logicalDevice->createDescriptorPool(poolCreateInfo);
  }

  void RenderTarget::createOffscreenImageDescriptorSet()
  {
    m_offscreenImageDescriptorSet = std::make_unique<DescriptorSet>(
      m_logicalDevice, *m_descriptorPool, m_layouts->getOffscreenImageDescriptorSetLayout());
  }

  void RenderTarget::createPostImageDescriptorSets()
  {
    m_sceneImageDescriptorSet = std::make_unique<DescriptorSet>(
      m_logicalDevice, *m_descriptorPool, m_layouts->getOffscreenImageDescriptorSetLayout());

    if constexpr (s_postPassesNeedPingPong)
    {
      m_pingPongImageDescriptorSet = std::make_unique<DescriptorSet>(
        m_logicalDevice, *m_descriptorPool, m_layouts->getOffscreenImageDescriptorSetLayout());
    }
  }

  void RenderTarget::createImGuiImageDescriptorSet()
  {
    m_imGuiImageDescriptorSet = std::make_unique<DescriptorSet>(
      m_logicalDevice, *m_descriptorPool, m_layouts->getImGuiImageDescriptorSetLayout());
  }

  void RenderTarget::createOutlineMaskDescriptorSet()
  {
    m_outlineMaskDescriptorSet = std::make_unique<DescriptorSet>(
      m_logicalDevice, *m_descriptorPool, m_layouts->getOutlineMaskDescriptorSetLayout());
  }

  void RenderTarget::createRayTracingImagesDescriptorSet()
  {
    m_rayTracingImagesDescriptorSet = std::make_unique<DescriptorSet>(
      m_logicalDevice, *m_descriptorPool, m_layouts->getRayTracingImagesDescriptorSetLayout());
  }

  void RenderTarget::createRayTracingOutputDescriptorSet()
  {
    m_rayTracingOutputDescriptorSet = std::make_unique<DescriptorSet>(
      m_logicalDevice, *m_descriptorPool, m_layouts->getRayTracingOutputDescriptorSetLayout());
  }

  void RenderTarget::createExposureBuffers()
  {
    constexpr vk::BufferUsageFlags usage = vk::BufferUsageFlagBits::eStorageBuffer | vk::BufferUsageFlagBits::eTransferDst;

    // The state is 12 bytes, padded to 16
    constexpr vk::DeviceSize exposureSize = 16;
    constexpr vk::DeviceSize histogramSize = s_exposureHistogramBins * sizeof(uint32_t);

    Buffers::createBuffer(m_logicalDevice, histogramSize, usage, vk::MemoryPropertyFlagBits::eDeviceLocal,
                          m_histogramBuffer, m_histogramMemory);

    Buffers::createBuffer(m_logicalDevice, exposureSize, usage, vk::MemoryPropertyFlagBits::eDeviceLocal,
                          m_exposureBuffer, m_exposureMemory);

    const std::array<vk::DescriptorBufferInfo, 2> infos {{
      { .buffer = *m_histogramBuffer, .offset = 0, .range = histogramSize },
      { .buffer = *m_exposureBuffer, .offset = 0, .range = exposureSize }
    }};

    m_exposureBufferInfos = infos;
  }

  void RenderTarget::createExposureDescriptorSet()
  {
    m_exposureDescriptorSet = std::make_unique<DescriptorSet>(
      m_logicalDevice, *m_descriptorPool, m_layouts->getExposureDescriptorSetLayout());
  }

  void RenderTarget::updateExposureDescriptorSets()
  {
    m_exposureDescriptorSet->updateDescriptorSets([this](const vk::DescriptorSet descriptorSet, const size_t frame)
    {
      return std::array {
        vk::WriteDescriptorSet {
          .dstSet = descriptorSet,
          .dstBinding = 0,
          .descriptorCount = 1,
          .descriptorType = vk::DescriptorType::eCombinedImageSampler,
          .pImageInfo = &m_offscreenResolveImageResources.at(frame).getDescriptorImageInfo()
        },
        vk::WriteDescriptorSet {
          .dstSet = descriptorSet,
          .dstBinding = 1,
          .descriptorCount = 1,
          .descriptorType = vk::DescriptorType::eStorageBuffer,
          .pBufferInfo = &m_exposureBufferInfos[0]
        },
        vk::WriteDescriptorSet {
          .dstSet = descriptorSet,
          .dstBinding = 2,
          .descriptorCount = 1,
          .descriptorType = vk::DescriptorType::eStorageBuffer,
          .pBufferInfo = &m_exposureBufferInfos[1]
        }
      };
    });
  }

  void RenderTarget::createRayTracingImageResources(const vk::Extent2D extent,
                                                    const MemoryRecovery recovery)
  {
    const ImageResourceConfig colorConfig {
      .imageResourceType = ImageResourceType::RayTracingOutput,
      .logicalDevice = m_logicalDevice,
      .extent = extent,
      .commandPool = m_commandPool,
      .rayTracingFormat = sceneColorFormat,
      .numSamples = vk::SampleCountFlagBits::e1,
      .sampler = m_layouts->getSampler(),
      .transitionOnCreate = false,
      .memoryRecovery = recovery
    };

    auto depthConfig = colorConfig;
    depthConfig.rayTracingFormat = vk::Format::eR32Sfloat;

    const auto numImages = m_logicalDevice->getMaxFramesInFlight();

    m_offscreenRayTracingImageResources.reserve(numImages);
    m_offscreenRayTracingDepthImageResources.reserve(numImages);

    for (size_t i = 0; i < numImages; ++i)
    {
      m_offscreenRayTracingImageResources.emplace_back(colorConfig);
      m_offscreenRayTracingDepthImageResources.emplace_back(depthConfig);
    }
  }

  bool RenderTarget::isMultisampled() const
  {
    return m_sceneSampleCount != vk::SampleCountFlagBits::e1;
  }

  const ImageResource& RenderTarget::sceneColorImage(const uint32_t currentFrame) const
  {
    return isMultisampled() ? m_offscreenColorImageResources.at(currentFrame)
                            : m_offscreenResolveImageResources.at(currentFrame);
  }

  bool RenderTarget::needsNewSceneAttachments() const
  {
    // Without depth images, a rebuild threw before it made them
    return m_extent.width != 0 && (m_sceneSampleCount != m_logicalDevice->getSceneSampleCount() ||
                                   m_offscreenDepthImageResources.empty());
  }

  void RenderTarget::recreateSceneAttachments()
  {
    // Drawn with the old sample count
    m_keptImage.reset();

    m_logicalDevice->retireFromPreviousFrame(std::make_shared<std::vector<ImageResource>>(
      std::exchange(m_offscreenColorImageResources, {})));
    m_logicalDevice->retireFromPreviousFrame(std::make_shared<std::vector<ImageResource>>(
      std::exchange(m_offscreenDepthImageResources, {})));

    createSceneAttachments(m_extent, MemoryRecovery::reclaim);
  }

  void RenderTarget::createSceneAttachments(const vk::Extent2D extent,
                                            const MemoryRecovery recovery)
  {
    const vk::SampleCountFlagBits sampleCount = m_logicalDevice->getSceneSampleCount();

    ImageResourceConfig imageResourceConfig {
      .logicalDevice = m_logicalDevice,
      .extent = extent,
      .commandPool = m_commandPool,
      .colorFormat = sceneColorFormat,
      .depthFormat = m_logicalDevice->getPhysicalDevice()->findDepthFormat(),
      .numSamples = sampleCount,
      .sampler = m_layouts->getSampler(),
      .transitionOnCreate = false,
      .memoryRecovery = recovery
    };

    auto colorImageResourceConfig = imageResourceConfig;
    colorImageResourceConfig.imageResourceType = ImageResourceType::Color;

    auto depthImageResourceConfig = imageResourceConfig;
    depthImageResourceConfig.imageResourceType = ImageResourceType::Depth;

    const auto numImages = m_logicalDevice->getMaxFramesInFlight();
    // Kept aside until all exist, so a throw never leaves images of two counts or a count without its images
    std::vector<ImageResource> colorImages;
    std::vector<ImageResource> depthImages;
    colorImages.reserve(numImages);
    depthImages.reserve(numImages);

    for (size_t i = 0; i < numImages; ++i)
    {
      if (sampleCount != vk::SampleCountFlagBits::e1)
      {
        colorImages.emplace_back(colorImageResourceConfig);
      }

      depthImages.emplace_back(depthImageResourceConfig);
    }

    m_sceneSampleCount = sampleCount;
    m_offscreenColorImageResources = std::move(colorImages);
    m_offscreenDepthImageResources = std::move(depthImages);
  }

  void RenderTarget::createOffscreenImageResources(const vk::Extent2D extent,
                                                   const MemoryRecovery recovery)
  {
    createSceneAttachments(extent, recovery);

    const ImageResourceConfig resolveImageResourceConfig {
      .imageResourceType = ImageResourceType::Resolve,
      .logicalDevice = m_logicalDevice,
      .extent = extent,
      .commandPool = m_commandPool,
      .resolveFormat = sceneColorFormat,
      .numSamples = vk::SampleCountFlagBits::e1,
      .sampler = m_layouts->getSampler(),
      .transitionOnCreate = false,
      .memoryRecovery = recovery
    };

    const auto numImages = m_logicalDevice->getMaxFramesInFlight();
    m_offscreenResolveImageResources.reserve(numImages);

    for (size_t i = 0; i < numImages; ++i)
    {
      m_offscreenResolveImageResources.emplace_back(resolveImageResourceConfig);
    }
  }

  void RenderTarget::createPostImageResources(const vk::Extent2D extent,
                                              const MemoryRecovery recovery)
  {
    ImageResourceConfig imageResourceConfig {
      .imageResourceType = ImageResourceType::Resolve,
      .logicalDevice = m_logicalDevice,
      .extent = extent,
      .commandPool = m_commandPool,
      .resolveFormat = displayColorFormat,
      .numSamples = vk::SampleCountFlagBits::e1,
      .sampler = m_layouts->getSampler(),
      .transitionOnCreate = false,
      .memoryRecovery = recovery
    };

    const auto numImages = m_logicalDevice->getMaxFramesInFlight();

    m_displayImageResources.reserve(numImages);

    for (size_t i = 0; i < numImages; ++i)
    {
      m_displayImageResources.emplace_back(imageResourceConfig);
    }

    if constexpr (s_postPassesNeedPingPong)
    {
      imageResourceConfig.resolveFormat = sceneColorFormat;

      m_pingPongImageResources.reserve(numImages);

      for (size_t i = 0; i < numImages; ++i)
      {
        m_pingPongImageResources.emplace_back(imageResourceConfig);
      }
    }
  }

  void RenderTarget::updateOffscreenImageDescriptorSets()
  {
    writeSampledImageSets(*m_sceneImageDescriptorSet, m_offscreenResolveImageResources);
    writeSampledImageSets(*m_offscreenImageDescriptorSet, m_displayImageResources);

    if (m_pingPongImageDescriptorSet)
    {
      writeSampledImageSets(*m_pingPongImageDescriptorSet, m_pingPongImageResources);
    }

    m_imGuiImageInfos.clear();
    for (const auto& displayImageResource : m_displayImageResources)
    {
      m_imGuiImageInfos.push_back({
        .imageView = displayImageResource.getImageView(),
        .imageLayout = vk::ImageLayout::eShaderReadOnlyOptimal
      });
    }

    m_imGuiImageDescriptorSet->updateDescriptorSets([this](const vk::DescriptorSet descriptorSet, const size_t frame)
    {
      return vk::WriteDescriptorSet {
        .dstSet = descriptorSet,
        .dstBinding = 0,
        .dstArrayElement = 0,
        .descriptorCount = 1,
        .descriptorType = vk::DescriptorType::eSampledImage,
        .pImageInfo = &m_imGuiImageInfos.at(frame)
      };
    });
  }

  const ImageResource& RenderTarget::getPostImageResource(const PostImage image,
                                                          const uint32_t currentFrame) const
  {
    switch (image)
    {
      case PostImage::scene: return m_offscreenResolveImageResources.at(currentFrame);
      case PostImage::pingPong: return m_pingPongImageResources.at(currentFrame);
      case PostImage::temporal:
        throw std::logic_error("the temporal image is written by the TemporalTarget, not by a post destination");
      case PostImage::display:
      case PostImage::none: break;
    }

    return m_displayImageResources.at(currentFrame);
  }

  void RenderTarget::createMousePickingImageResources(const vk::Extent2D extent,
                                                      const MemoryRecovery recovery)
  {
    const ImageResourceConfig imageResourceConfig {
      .logicalDevice = m_logicalDevice,
      .extent = extent,
      .commandPool = m_commandPool,
      .colorFormat = vk::Format::eR32G32B32A32Uint,
      .depthFormat = m_logicalDevice->getPhysicalDevice()->findDepthFormat(),
      .numSamples = vk::SampleCountFlagBits::e1,
      .transitionOnCreate = false,
      .memoryRecovery = recovery
    };

    auto colorImageResourceConfig = imageResourceConfig;
    colorImageResourceConfig.imageResourceType = ImageResourceType::Color;

    auto depthImageResourceConfig = imageResourceConfig;
    depthImageResourceConfig.imageResourceType = ImageResourceType::Depth;

    const auto numImages = m_logicalDevice->getMaxFramesInFlight();

    m_mousePickingColorImageResources.reserve(numImages);
    m_mousePickingDepthImageResources.reserve(numImages);

    for (size_t i = 0; i < numImages; ++i)
    {
      m_mousePickingColorImageResources.emplace_back(colorImageResourceConfig);
      m_mousePickingDepthImageResources.emplace_back(depthImageResourceConfig);
    }
  }

  void RenderTarget::createOutlineMaskImageResources(const vk::Extent2D extent,
                                                     const MemoryRecovery recovery)
  {
    const ImageResourceConfig imageResourceConfig {
      .imageResourceType = ImageResourceType::Color,
      .logicalDevice = m_logicalDevice,
      .extent = extent,
      .commandPool = m_commandPool,
      .colorFormat = vk::Format::eR8Uint,
      .numSamples = vk::SampleCountFlagBits::e1,
      .transitionOnCreate = false,
      .memoryRecovery = recovery
    };

    const auto numImages = m_logicalDevice->getMaxFramesInFlight();

    m_outlineMaskImageResources.reserve(numImages);

    for (size_t i = 0; i < numImages; ++i)
    {
      m_outlineMaskImageResources.emplace_back(imageResourceConfig);
    }
  }

} // namespace vke
