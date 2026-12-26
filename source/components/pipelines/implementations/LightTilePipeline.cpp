#include "LightTilePipeline.h"
#include "components/commandBuffer/CommandBuffer.h"
#include "components/lighting/LightTileBuffers.h"
#include "components/logicalDevice/LogicalDevice.h"
#include <algorithm>

namespace vke {

  namespace {

    void barrier(const CommandBuffer& commandBuffer,
                 const vk::PipelineStageFlags2 srcStage,
                 const vk::AccessFlags2 srcAccess,
                 const vk::PipelineStageFlags2 dstStage,
                 const vk::AccessFlags2 dstAccess)
    {
      const vk::MemoryBarrier2 memoryBarrier {
        .srcStageMask = srcStage,
        .srcAccessMask = srcAccess,
        .dstStageMask = dstStage,
        .dstAccessMask = dstAccess
      };

      commandBuffer.pipelineBarrier({ .memoryBarrierCount = 1, .pMemoryBarriers = &memoryBarrier });
    }

  } // namespace

  LightTilePipeline::LightTilePipeline(const std::shared_ptr<LogicalDevice>& logicalDevice,
                                       const vk::DescriptorSetLayout lightTileDescriptorSetLayout)
  {
    ComputePipelineOptions options {
      .shaders { .computeShader = "assets/shaders/lighting/LightTiles.comp.spv" },
      .descriptorSetLayouts { lightTileDescriptorSetLayout }
    };
    options.pushConstantRanges.push_back({
      .stageFlags = vk::ShaderStageFlagBits::eCompute,
      .offset = 0,
      .size = sizeof(uint32_t)
    });

    createPipeline(logicalDevice, options);

    setDebugName(*logicalDevice, "lightTiles");
  }

  void LightTilePipeline::record(const CommandBuffer& commandBuffer,
                                 const LightTileFrame& frame) const
  {
    for (const LightTileView& view : frame.views)
    {
      commandBuffer.copyBuffer(frame.stagingBuffer, frame.buffer, view.copy);
    }

    barrier(commandBuffer, vk::PipelineStageFlagBits2::eAllTransfer, vk::AccessFlagBits2::eTransferWrite,
            vk::PipelineStageFlagBits2::eComputeShader | vk::PipelineStageFlagBits2::eFragmentShader,
            vk::AccessFlagBits2::eShaderStorageRead | vk::AccessFlagBits2::eShaderStorageWrite);

    // With no light to mask, the lists are all the fragment shaders read
    if (std::ranges::all_of(frame.views, [](const LightTileView& view) { return view.maskWords == 0; }))
    {
      return;
    }

    commandBuffer.bindPipeline(vk::PipelineBindPoint::eCompute, m_pipeline);
    commandBuffer.bindDescriptorSets(vk::PipelineBindPoint::eCompute, m_pipelineLayout, 0, { frame.descriptorSet });

    bool dispatched = false;

    for (const LightTileView& view : frame.views)
    {
      if (view.maskWords == 0)
      {
        continue;
      }

      // The views write regions of their own, but of one buffer, which synchronization validation tracks as a whole
      if (dispatched)
      {
        barrier(commandBuffer, vk::PipelineStageFlagBits2::eComputeShader, vk::AccessFlagBits2::eShaderStorageWrite,
                vk::PipelineStageFlagBits2::eComputeShader,
                vk::AccessFlagBits2::eShaderStorageRead | vk::AccessFlagBits2::eShaderStorageWrite);
      }

      dispatched = true;

      commandBuffer.pushConstants<uint32_t>(m_pipelineLayout, vk::ShaderStageFlagBits::eCompute, 0, view.base);
      commandBuffer.dispatch(view.groupsX, view.groupsY, view.maskWords);
    }

    barrier(commandBuffer, vk::PipelineStageFlagBits2::eComputeShader, vk::AccessFlagBits2::eShaderStorageWrite,
            vk::PipelineStageFlagBits2::eComputeShader | vk::PipelineStageFlagBits2::eFragmentShader,
            vk::AccessFlagBits2::eShaderStorageRead);
  }

} // namespace vke
