#include "ExposurePipeline.h"
#include "components/commandBuffer/CommandBuffer.h"
#include "components/logicalDevice/LogicalDevice.h"
#include "components/renderingManager/Exposure.h"
#include "utilities/ComputeDispatch.h"

namespace vke {

  namespace {

    constexpr vk::PipelineStageFlags2 computeStage = vk::PipelineStageFlagBits2::eComputeShader;
    constexpr vk::AccessFlags2 storageWrite = vk::AccessFlagBits2::eShaderStorageWrite;
    constexpr vk::AccessFlags2 storageReadWrite = vk::AccessFlagBits2::eShaderStorageRead | storageWrite;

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

  ExposurePipeline::Pass::Pass(const std::shared_ptr<LogicalDevice>& logicalDevice,
                               const vk::DescriptorSetLayout layout,
                               const char* shader,
                               const uint32_t pushSize,
                               const char* debugName)
  {
    ComputePipelineOptions options {
      .shaders { .computeShader = shader },
      .descriptorSetLayouts { layout }
    };

    if (pushSize != 0)
    {
      options.pushConstantRanges.push_back({ .stageFlags = vk::ShaderStageFlagBits::eCompute, .offset = 0, .size = pushSize });
    }

    ComputePipeline::createPipeline(logicalDevice, options);

    setDebugName(*logicalDevice, debugName);
  }

  void ExposurePipeline::Pass::bind(const CommandBuffer& commandBuffer,
                                    const vk::DescriptorSet descriptorSet) const
  {
    commandBuffer.bindPipeline(vk::PipelineBindPoint::eCompute, m_pipeline);

    commandBuffer.bindDescriptorSets(vk::PipelineBindPoint::eCompute, m_pipelineLayout, 0, { descriptorSet });
  }

  ExposurePipeline::ExposurePipeline(const std::shared_ptr<LogicalDevice>& logicalDevice,
                                     const vk::DescriptorSetLayout exposureDescriptorSetLayout)
    : m_histogram(logicalDevice, exposureDescriptorSetLayout, "assets/shaders/post/ExposureHistogram.comp.spv", 0,
                  "exposureHistogram"),
      m_average(logicalDevice, exposureDescriptorSetLayout, "assets/shaders/post/ExposureAverage.comp.spv",
                sizeof(ExposureAveragePush), "exposureAverage")
  {
  }

  void ExposurePipeline::record(const std::shared_ptr<CommandBuffer>& commandBuffer,
                                const vk::DescriptorSet exposureDescriptorSet,
                                const vk::Extent2D extent,
                                const ExposureAveragePush& push,
                                const bool buffersZeroed) const
  {
    // The earlier frames' average pass before the histogram, and their tonemap reads before the average rewrites the
    // scale; on the frame that zeroed the buffers, the zeroing too
    vk::PipelineStageFlags2 srcStage = computeStage | vk::PipelineStageFlagBits2::eFragmentShader;
    vk::AccessFlags2 srcAccess = storageWrite;

    if (buffersZeroed)
    {
      srcStage |= vk::PipelineStageFlagBits2::eAllTransfer;
      srcAccess |= vk::AccessFlagBits2::eTransferWrite;
    }

    barrier(*commandBuffer, srcStage, srcAccess, computeStage, storageReadWrite);

    m_histogram.bind(*commandBuffer, exposureDescriptorSet);

    commandBuffer->dispatch(dispatchGroupCount(extent.width, s_histogramTileSize),
                            dispatchGroupCount(extent.height, s_histogramTileSize), 1);

    barrier(*commandBuffer, computeStage, storageWrite, computeStage, storageReadWrite);

    m_average.bind(*commandBuffer, exposureDescriptorSet);

    m_average.push(*commandBuffer, push);

    commandBuffer->dispatch(1, 1, 1);

    barrier(*commandBuffer, computeStage, storageWrite, vk::PipelineStageFlagBits2::eFragmentShader,
            vk::AccessFlagBits2::eShaderStorageRead);
  }

} // namespace vke
