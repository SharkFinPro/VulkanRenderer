#include "SmoothNormalsPipeline.h"
#include "../../commandBuffer/CommandBuffer.h"
#include "../../logicalDevice/LogicalDevice.h"

namespace vke {

  std::vector<vk::DescriptorSetLayoutBinding> SmoothNormalsPipeline::layoutBindings()
  {
    std::vector<vk::DescriptorSetLayoutBinding> bindings;

    // 0 bind vertices, 1 posed vertices, 2 indices, 3 adjacency offsets,
    // 4 adjacency, 5 bind smooth normals, 6 welded indices -- matching
    // SmoothNormals.comp.
    for (uint32_t binding = 0; binding < 7; binding++)
    {
      bindings.push_back({
        .binding = binding,
        .descriptorType = vk::DescriptorType::eStorageBuffer,
        .descriptorCount = 1,
        .stageFlags = vk::ShaderStageFlagBits::eCompute
      });
    }

    return bindings;
  }

  SmoothNormalsPipeline::SmoothNormalsPipeline(const std::shared_ptr<LogicalDevice>& logicalDevice,
                                               const vk::DescriptorSetLayout submeshLayout)
  {
    const vk::PushConstantRange pushConstantRange {
      .stageFlags = vk::ShaderStageFlagBits::eCompute,
      .offset = 0,
      .size = sizeof(Push)
    };

    const ComputePipelineOptions computePipelineOptions {
      .shaders {
        .computeShader = "assets/shaders/compute/SmoothNormals.comp.spv",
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

  void SmoothNormalsPipeline::bind(const CommandBuffer& commandBuffer) const
  {
    commandBuffer.bindPipeline(vk::PipelineBindPoint::eCompute, ComputePipeline::m_pipeline);
  }

  void SmoothNormalsPipeline::dispatch(const CommandBuffer& commandBuffer,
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

    commandBuffer.dispatch((vertexCount + GROUP_SIZE - 1) / GROUP_SIZE, 1, 1);
  }

} // namespace vke
