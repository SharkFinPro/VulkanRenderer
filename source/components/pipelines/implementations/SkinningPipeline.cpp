#include "SkinningPipeline.h"
#include "components/commandBuffer/CommandBuffer.h"
#include "utilities/ComputeDispatch.h"
#include <cassert>

namespace vke {

  SkinningPipeline::SkinningPipeline(const std::shared_ptr<LogicalDevice>& logicalDevice)
  {
    const ComputePipelineOptions options {
      .shaders {
        .computeShader = "assets/shaders/skinning/Skin.comp.spv"
      },
      .pushConstantRanges {
        {
          .stageFlags = vk::ShaderStageFlagBits::eCompute,
          .offset = 0,
          .size = sizeof(SkinningPush)
        }
      }
    };

    createPipeline(logicalDevice, options);

    setDebugName(*logicalDevice, "skinning");
  }

  void SkinningPipeline::bind(const CommandBuffer& commandBuffer) const
  {
    commandBuffer.bindPipeline(vk::PipelineBindPoint::eCompute, m_pipeline);
  }

  void SkinningPipeline::skin(const CommandBuffer& commandBuffer,
                              const SkinningPush& push) const
  {
    assert(push.vertexCount <= s_maxVertices);

    commandBuffer.pushConstants(m_pipelineLayout, vk::ShaderStageFlagBits::eCompute, 0, push);
    commandBuffer.dispatch(dispatchGroupCount(push.vertexCount, s_groupSize), 1, 1);
  }

} // namespace vke
