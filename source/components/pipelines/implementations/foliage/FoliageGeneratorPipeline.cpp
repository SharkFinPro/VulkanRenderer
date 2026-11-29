#include "FoliageGeneratorPipeline.h"

namespace vke {

  FoliageGeneratorPipeline::FoliageGeneratorPipeline(const std::shared_ptr<LogicalDevice>& logicalDevice,
                                                     const std::string& computeShader,
                                                     const uint32_t pushConstantSize)
    : m_pushConstantSize(pushConstantSize)
  {
    const ComputePipelineOptions computePipelineOptions {
      .shaders {
        .computeShader = computeShader
      },
      .pushConstantRanges {
        {
          .stageFlags = vk::ShaderStageFlagBits::eCompute,
          .offset = 0,
          .size = pushConstantSize
        }
      }
    };

    createPipeline(logicalDevice, computePipelineOptions);
  }

  void FoliageGeneratorPipeline::bind(const std::shared_ptr<CommandBuffer>& commandBuffer) const
  {
    commandBuffer->bindPipeline(vk::PipelineBindPoint::eCompute, *m_pipeline);
  }

} // namespace vke
