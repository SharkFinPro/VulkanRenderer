#include "BloomPass.h"
#include "Bloom.h"
#include "BloomTarget.h"
#include "components/commandBuffer/CommandBuffer.h"
#include "components/pipelines/pipelineManager/PipelineManager.h"
#include <array>
#include <cstddef>
#include <initializer_list>

namespace vke {

  namespace {

    // What a level goes through. A level is written as a color attachment, then read by the next pass; the first write
    // of a frame discards what the previous frame left, and the upsample adds onto a level the downsample wrote.
    enum class Transition { discard, toRead, toLoad };

    struct TransitionInfo {
      vk::PipelineStageFlags2 srcStage;
      vk::AccessFlags2 srcAccess;
      vk::PipelineStageFlags2 dstStage;
      vk::AccessFlags2 dstAccess;
      vk::ImageLayout oldLayout;
      vk::ImageLayout newLayout;
    };

    constexpr vk::PipelineStageFlags2 fragmentStage = vk::PipelineStageFlagBits2::eFragmentShader;
    constexpr vk::PipelineStageFlags2 attachmentStage = vk::PipelineStageFlagBits2::eColorAttachmentOutput;

    TransitionInfo transitionInfo(const Transition transition)
    {
      switch (transition)
      {
        case Transition::discard:
          // The previous frame's reads of the level, the tonemap's and the downsample's or upsample's, are done first
          return { fragmentStage | attachmentStage, vk::AccessFlagBits2::eNone,
                   attachmentStage, vk::AccessFlagBits2::eColorAttachmentWrite,
                   vk::ImageLayout::eUndefined, vk::ImageLayout::eColorAttachmentOptimal };
        case Transition::toRead:
          return { attachmentStage, vk::AccessFlagBits2::eColorAttachmentWrite,
                   fragmentStage, vk::AccessFlagBits2::eShaderSampledRead,
                   vk::ImageLayout::eColorAttachmentOptimal, vk::ImageLayout::eShaderReadOnlyOptimal };
        case Transition::toLoad:
          break;
      }

      return { fragmentStage, vk::AccessFlagBits2::eShaderSampledRead,
               attachmentStage, vk::AccessFlagBits2::eColorAttachmentRead | vk::AccessFlagBits2::eColorAttachmentWrite,
               vk::ImageLayout::eShaderReadOnlyOptimal, vk::ImageLayout::eColorAttachmentOptimal };
    }

    struct LevelTransition {
      uint32_t level;
      Transition transition;
    };

    vk::ImageMemoryBarrier2 levelBarrier(const vk::Image image,
                                         const LevelTransition levelTransition)
    {
      const TransitionInfo info = transitionInfo(levelTransition.transition);

      return vk::ImageMemoryBarrier2 {
        .srcStageMask = info.srcStage,
        .srcAccessMask = info.srcAccess,
        .dstStageMask = info.dstStage,
        .dstAccessMask = info.dstAccess,
        .oldLayout = info.oldLayout,
        .newLayout = info.newLayout,
        .srcQueueFamilyIndex = vk::QueueFamilyIgnored,
        .dstQueueFamilyIndex = vk::QueueFamilyIgnored,
        .image = image,
        .subresourceRange = {
          .aspectMask = vk::ImageAspectFlagBits::eColor,
          .baseMipLevel = levelTransition.level,
          .levelCount = 1,
          .baseArrayLayer = 0,
          .layerCount = 1
        }
      };
    }

    // One barrier for the transitions of up to two levels
    void transitionLevels(const BloomPassInfo& info,
                          const std::initializer_list<LevelTransition> transitions)
    {
      std::array<vk::ImageMemoryBarrier2, 2> barriers {};
      uint32_t count = 0;

      for (const LevelTransition& transition : transitions)
      {
        barriers[count++] = levelBarrier(info.target.getImage(), transition);
      }

      info.commandBuffer->pipelineBarrier({
        .imageMemoryBarrierCount = count,
        .pImageMemoryBarriers = barriers.data()
      });
    }

    void setViewportAndScissor(const CommandBuffer& commandBuffer,
                               const vk::Extent2D extent)
    {
      commandBuffer.setViewport({
        .x = 0.0f,
        .y = 0.0f,
        .width = static_cast<float>(extent.width),
        .height = static_cast<float>(extent.height),
        .minDepth = 0.0f,
        .maxDepth = 1.0f
      });

      commandBuffer.setScissor({ .offset = { 0, 0 }, .extent = extent });
    }

    void beginLevel(const BloomPassInfo& info,
                    const uint32_t level,
                    const vk::AttachmentLoadOp loadOp)
    {
      const vk::Extent2D extent = info.target.getLevelExtent(level);

      setViewportAndScissor(*info.commandBuffer, extent);

      const vk::RenderingAttachmentInfo attachment {
        .imageView = info.target.getLevelImageView(level),
        .imageLayout = vk::ImageLayout::eColorAttachmentOptimal,
        .resolveMode = vk::ResolveModeFlagBits::eNone,
        .loadOp = loadOp,
        .storeOp = vk::AttachmentStoreOp::eStore
      };

      info.commandBuffer->beginRendering({
        .renderArea = { .offset = { 0, 0 }, .extent = extent },
        .layerCount = 1,
        .colorAttachmentCount = 1,
        .pColorAttachments = &attachment
      });
    }

    // The fullscreen triangle into one level
    void drawLevel(const BloomPassInfo& info,
                   const uint32_t level,
                   const vk::AttachmentLoadOp loadOp)
    {
      beginLevel(info, level, loadOp);

      info.commandBuffer->draw(3, 1, 0, 0);

      info.commandBuffer->endRendering();
    }

    void recordPrefilter(const BloomPassInfo& info)
    {
      const PipelineManager& pipelines = *info.pipelineManager;
      const vk::Extent2D extent = info.target.getLevelExtent(0);
      const ExposureSettings& exposure = info.settings.exposure;

      transitionLevels(info, { { 0, Transition::discard } });

      pipelines.bindGraphicsPipeline(info.commandBuffer, PipelineType::bloomPrefilter);
      pipelines.bindGraphicsPipelineDescriptorSet(info.commandBuffer, PipelineType::bloomPrefilter, info.sourceSet, 0);
      pipelines.bindGraphicsPipelineDescriptorSet(info.commandBuffer, PipelineType::bloomPrefilter, info.exposureSet, 1);

      const BloomPrefilterPush push {
        .invDestWidth = 1.0f / static_cast<float>(extent.width),
        .invDestHeight = 1.0f / static_cast<float>(extent.height),
        .automaticExposure = exposure.mode == ExposureMode::automatic ? 1u : 0u,
        .exposureScale = exposureScale(exposure.exposureEv),
        .threshold = info.settings.bloom.threshold,
        .knee = info.settings.bloom.knee
      };

      pipelines.pushGraphicsPipelineConstants(info.commandBuffer, PipelineType::bloomPrefilter,
                                              vk::ShaderStageFlagBits::eFragment, 0, push);

      drawLevel(info, 0, vk::AttachmentLoadOp::eDontCare);
    }

    // Each level below level 0 from the one above it
    void recordDownsamples(const BloomPassInfo& info)
    {
      const PipelineManager& pipelines = *info.pipelineManager;

      pipelines.bindGraphicsPipeline(info.commandBuffer, PipelineType::bloomDownsample);

      for (uint32_t level = 1; level < info.target.getLevelCount(); ++level)
      {
        transitionLevels(info, { { level - 1, Transition::toRead }, { level, Transition::discard } });

        pipelines.bindGraphicsPipelineDescriptorSet(info.commandBuffer, PipelineType::bloomDownsample,
                                                    info.target.getLevelDescriptorSet(level - 1), 0);

        const vk::Extent2D extent = info.target.getLevelExtent(level);

        const BloomDownsamplePush push {
          .invDestWidth = 1.0f / static_cast<float>(extent.width),
          .invDestHeight = 1.0f / static_cast<float>(extent.height)
        };

        pipelines.pushGraphicsPipelineConstants(info.commandBuffer, PipelineType::bloomDownsample,
                                                vk::ShaderStageFlagBits::eFragment, 0, push);

        drawLevel(info, level, vk::AttachmentLoadOp::eDontCare);
      }
    }

    // Each level added onto the one above it, from the smallest up
    void recordUpsamples(const BloomPassInfo& info)
    {
      const PipelineManager& pipelines = *info.pipelineManager;

      pipelines.bindGraphicsPipeline(info.commandBuffer, PipelineType::bloomUpsample);

      for (uint32_t level = info.target.getLevelCount() - 1; level > 0; --level)
      {
        const uint32_t destination = level - 1;

        transitionLevels(info, { { destination, Transition::toLoad }, { level, Transition::toRead } });

        pipelines.bindGraphicsPipelineDescriptorSet(info.commandBuffer, PipelineType::bloomUpsample,
                                                    info.target.getLevelDescriptorSet(level), 0);

        const vk::Extent2D extent = info.target.getLevelExtent(destination);

        const BloomUpsamplePush push {
          .invDestWidth = 1.0f / static_cast<float>(extent.width),
          .invDestHeight = 1.0f / static_cast<float>(extent.height),
          .radius = info.settings.bloom.radius
        };

        pipelines.pushGraphicsPipelineConstants(info.commandBuffer, PipelineType::bloomUpsample,
                                                vk::ShaderStageFlagBits::eFragment, 0, push);

        drawLevel(info, destination, vk::AttachmentLoadOp::eLoad);
      }
    }

  } // namespace

  void recordBloom(const BloomPassInfo& info)
  {
    recordPrefilter(info);

    recordDownsamples(info);

    recordUpsamples(info);

    // Level 0 is read by the tonemap pass
    transitionLevels(info, { { 0, Transition::toRead } });

    setViewportAndScissor(*info.commandBuffer, info.viewExtent);
  }

} // namespace vke
