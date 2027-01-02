#include "SkinningPipeline.h"
#include "vertexInputs/Vertex.h"
#include "components/assets/objects/RiggedModelFile.h"
#include "components/commandBuffer/CommandBuffer.h"
#include "utilities/ComputeDispatch.h"
#include <cassert>
#include <cstddef>

namespace vke {

  // As Skin.comp declares them
  static_assert(sizeof(Vertex) == 48 && offsetof(Vertex, pos) == 0 && offsetof(Vertex, padding1) == 12 &&
                offsetof(Vertex, normal) == 16 && offsetof(Vertex, padding2) == 28 &&
                offsetof(Vertex, texCoord) == 32 && offsetof(Vertex, padding3) == 40);
  static_assert(offsetof(ShapeDelta, shape) == 12 && offsetof(ShapeDelta, normal) == 16 && sizeof(ShapeDelta) == 32);
  static_assert(offsetof(SkinVertex, joints) == 0 && offsetof(SkinVertex, weights) == 8);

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
