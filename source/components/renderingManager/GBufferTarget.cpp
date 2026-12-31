#include "GBufferTarget.h"
#include "AttachmentImages.h"
#include "RenderTargetFormats.h"
#include "RenderTargetLayouts.h"
#include "VelocityTarget.h"
#include "components/commandBuffer/CommandBuffer.h"
#include "components/logicalDevice/LogicalDevice.h"
#include "utilities/Images.h"
#include <utility>

namespace vke {

  namespace {

    constexpr std::array names { "gbufferColor", "gbufferSpecular", "gbufferNormal" };

    constexpr vk::PipelineStageFlags2 sampled =
      vk::PipelineStageFlagBits2::eFragmentShader | vk::PipelineStageFlagBits2::eComputeShader;

    // All zero, so the color's alpha marks nothing
    constexpr vk::ClearValue clearValue = vk::ClearColorValue(0.0f, 0.0f, 0.0f, 0.0f);

  } // namespace

  GBufferTarget::GBufferTarget(const std::shared_ptr<LogicalDevice>& logicalDevice,
                               const RenderTargetLayouts& layouts,
                               const VelocityTarget& velocityTarget)
    : m_extent(velocityTarget.getExtent())
  {
    createImages(logicalDevice);

    createDescriptorSet(logicalDevice, layouts, velocityTarget.getDepthImageView());
  }

  void GBufferTarget::createImages(const std::shared_ptr<LogicalDevice>& logicalDevice)
  {
    const LightingSpace space = logicalDevice->getLightingSpace();
    const std::array formats { gbufferColorFormat(space), gbufferSpecularFormat(space), gbufferNormalFormat };

    for (size_t i = 0; i < m_attachments.size(); ++i)
    {
      auto& [memory, image, view] = m_attachments[i];

      auto [newMemory, newImage] = createSampledAttachmentImage(logicalDevice, m_extent, formats[i],
                                                                vk::ImageUsageFlagBits::eColorAttachment);
      image = std::move(newImage);
      memory = std::move(newMemory);
      view = Images::createImageView(logicalDevice, *image, formats[i], vk::ImageAspectFlagBits::eColor, 1,
                                     vk::ImageViewType::e2D, 1);

      logicalDevice->setObjectName(*image, names[i]);
    }
  }

  void GBufferTarget::createDescriptorSet(const std::shared_ptr<LogicalDevice>& logicalDevice,
                                          const RenderTargetLayouts& layouts,
                                          const vk::ImageView depthView)
  {
    const vk::DescriptorPoolSize poolSize { vk::DescriptorType::eCombinedImageSampler, 4 };
    m_descriptorPool =
      logicalDevice->createDescriptorPool({ .maxSets = 1, .poolSizeCount = 1, .pPoolSizes = &poolSize });

    const vk::DescriptorSetLayout setLayout = layouts.getGBufferDescriptorSetLayout();

    auto sets = logicalDevice->allocateDescriptorSets({
      .descriptorPool = *m_descriptorPool,
      .descriptorSetCount = 1,
      .pSetLayouts = &setLayout
    });

    // The pool frees its set, so the handle is kept without its RAII owner
    m_descriptorSet = sets.front().release();

    std::array<vk::DescriptorImageInfo, 4> imageInfos;
    std::array<vk::WriteDescriptorSet, 4> writes;

    for (uint32_t binding = 0; binding < imageInfos.size(); ++binding)
    {
      const bool depth = binding == m_attachments.size();

      // Nearest, since normals, depths and the marker are not values a filter can blend
      imageInfos[binding] = {
        .sampler = layouts.getMaskSampler(),
        .imageView = depth ? depthView : *m_attachments[binding].view,
        .imageLayout = depth ? vk::ImageLayout::eDepthStencilReadOnlyOptimal
                             : vk::ImageLayout::eShaderReadOnlyOptimal
      };

      writes[binding] = {
        .dstSet = m_descriptorSet,
        .dstBinding = binding,
        .descriptorCount = 1,
        .descriptorType = vk::DescriptorType::eCombinedImageSampler,
        .pImageInfo = &imageInfos[binding]
      };
    }

    logicalDevice->updateDescriptorSets(writes);
  }

  vk::DescriptorSet GBufferTarget::getDescriptorSet() const
  {
    return m_descriptorSet;
  }

  void GBufferTarget::beginRendering(const std::shared_ptr<CommandBuffer>& commandBuffer,
                                     const VelocityTarget& velocityTarget) const
  {
    std::array<vk::ImageMemoryBarrier2, 3> barriers;
    std::array<vk::RenderingAttachmentInfo, 4> colorAttachments;

    colorAttachments[0] = velocityTarget.velocityAttachment(vk::AttachmentLoadOp::eClear);

    for (size_t i = 0; i < m_attachments.size(); ++i)
    {
      // Last sampled in the previous frame or earlier in this one; cleared, so the old contents are discarded
      barriers[i] = attachmentBarrier(
        *m_attachments[i].image, vk::ImageAspectFlagBits::eColor,
        { sampled, vk::AccessFlagBits2::eNone },
        { vk::PipelineStageFlagBits2::eColorAttachmentOutput, vk::AccessFlagBits2::eColorAttachmentWrite },
        { vk::ImageLayout::eUndefined, vk::ImageLayout::eColorAttachmentOptimal });

      colorAttachments[i + 1] = {
        .imageView = *m_attachments[i].view,
        .imageLayout = vk::ImageLayout::eColorAttachmentOptimal,
        .resolveMode = vk::ResolveModeFlagBits::eNone,
        .loadOp = vk::AttachmentLoadOp::eClear,
        .storeOp = vk::AttachmentStoreOp::eStore,
        .clearValue = clearValue
      };
    }

    velocityTarget.discard(commandBuffer);

    commandBuffer->pipelineBarrier({
      .imageMemoryBarrierCount = static_cast<uint32_t>(barriers.size()),
      .pImageMemoryBarriers = barriers.data()
    });

    const vk::RenderingAttachmentInfo depthAttachment = velocityTarget.depthAttachment(vk::AttachmentLoadOp::eClear);

    commandBuffer->beginRendering({
      .renderArea = { .offset = { 0, 0 }, .extent = m_extent },
      .layerCount = 1,
      .colorAttachmentCount = static_cast<uint32_t>(colorAttachments.size()),
      .pColorAttachments = colorAttachments.data(),
      .pDepthAttachment = &depthAttachment
    });
  }

  void GBufferTarget::endRendering(const std::shared_ptr<CommandBuffer>& commandBuffer,
                                   const VelocityTarget& velocityTarget) const
  {
    commandBuffer->endRendering();

    velocityTarget.readDepth(commandBuffer);

    std::array<vk::ImageMemoryBarrier2, 3> barriers;

    for (size_t i = 0; i < m_attachments.size(); ++i)
    {
      barriers[i] = attachmentBarrier(
        *m_attachments[i].image, vk::ImageAspectFlagBits::eColor,
        { vk::PipelineStageFlagBits2::eColorAttachmentOutput, vk::AccessFlagBits2::eColorAttachmentWrite },
        { sampled, vk::AccessFlagBits2::eShaderSampledRead },
        { vk::ImageLayout::eColorAttachmentOptimal, vk::ImageLayout::eShaderReadOnlyOptimal });
    }

    commandBuffer->pipelineBarrier({
      .imageMemoryBarrierCount = static_cast<uint32_t>(barriers.size()),
      .pImageMemoryBarriers = barriers.data()
    });
  }

} // namespace vke
