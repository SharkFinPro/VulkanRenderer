#include "SkinningPipeline.h"
#include "../../commandBuffer/CommandBuffer.h"
#include "../../logicalDevice/LogicalDevice.h"

namespace vke {

  std::vector<vk::DescriptorSetLayoutBinding> SkinningPipeline::layoutBindings()
  {
    return {
      // Bind-pose vertices, uploaded once and never written again.
      {
        .binding = 0,
        .descriptorType = vk::DescriptorType::eStorageBuffer,
        .descriptorCount = 1,
        .stageFlags = vk::ShaderStageFlagBits::eCompute
      },
      // Posed vertices. Also the acceleration structure's build input and the
      // raster path's vertex buffer: one buffer, so the two paths cannot be
      // looking at different geometry.
      {
        .binding = 1,
        .descriptorType = vk::DescriptorType::eStorageBuffer,
        .descriptorCount = 1,
        .stageFlags = vk::ShaderStageFlagBits::eCompute
      },
      // The bone palette. SkinVertices.comp defines SKINNING_PALETTE_BINDING to
      // 2 before including Skinning.glsl, so this must stay in step with it.
      {
        .binding = 2,
        .descriptorType = vk::DescriptorType::eStorageBuffer,
        .descriptorCount = 1,
        .stageFlags = vk::ShaderStageFlagBits::eCompute
      }
    };
  }

  SkinningPipeline::SkinningPipeline(const std::shared_ptr<LogicalDevice>& logicalDevice,
                                     const vk::DescriptorSetLayout submeshLayout)
  {
    const vk::PushConstantRange pushConstantRange {
      .stageFlags = vk::ShaderStageFlagBits::eCompute,
      .offset = 0,
      .size = sizeof(Push)
    };

    const ComputePipelineOptions computePipelineOptions {
      .shaders {
        .computeShader = "assets/shaders/compute/SkinVertices.comp.spv",
      },
      .pushConstantRanges {
        pushConstantRange
      },
      .descriptorSetLayouts {
        submeshLayout
      },
    };

    ComputePipeline::createPipeline(logicalDevice, computePipelineOptions);
  }

  void SkinningPipeline::bind(const CommandBuffer& commandBuffer) const
  {
    commandBuffer.bindPipeline(vk::PipelineBindPoint::eCompute, ComputePipeline::m_pipeline);
  }

  void SkinningPipeline::dispatch(const CommandBuffer& commandBuffer,
                                  const vk::DescriptorSet descriptorSet,
                                  const uint32_t vertexCount) const
  {
    commandBuffer.bindDescriptorSets(
      vk::PipelineBindPoint::eCompute,
      ComputePipeline::m_pipelineLayout,
      0,
      { descriptorSet }
    );

    const Push push { .vertexCount = vertexCount };

    commandBuffer.pushConstants(*ComputePipeline::m_pipelineLayout,
                                 vk::ShaderStageFlagBits::eCompute, 0, push);

    // Rounded up, and the shader bounds-checks the tail: a submesh whose vertex
    // count is not a multiple of the group size would otherwise either lose its
    // last few vertices or write past the buffer.
    commandBuffer.dispatch((vertexCount + GROUP_SIZE - 1) / GROUP_SIZE, 1, 1);
  }

} // namespace vke
