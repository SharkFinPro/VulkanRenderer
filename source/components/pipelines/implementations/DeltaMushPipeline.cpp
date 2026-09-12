#include "DeltaMushPipeline.h"
#include "../../commandBuffer/CommandBuffer.h"
#include "../../logicalDevice/LogicalDevice.h"
#include <stdexcept>

namespace vke {

  std::vector<vk::DescriptorSetLayoutBinding> DeltaMushPipeline::layoutBindings()
  {
    std::vector<vk::DescriptorSetLayoutBinding> bindings;

    // 0 source positions, 1 target positions, 2 indices, 3 adjacency offsets,
    // 4 adjacency, 5 deltas, 6 posed vertices, 7 welded indices, 8 bind smoothed
    // normals, 9 bone palette -- matching DeltaMush.comp.
    for (uint32_t binding = 0; binding < 10; binding++)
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

  DeltaMushPipeline::DeltaMushPipeline(const std::shared_ptr<LogicalDevice>& logicalDevice,
                                       const vk::DescriptorSetLayout submeshLayout,
                                       const uint32_t iterations)
    : m_iterations(iterations)
  {
    if (iterations % 2 != 0)
    {
      throw std::invalid_argument(
        "DeltaMushPipeline: an odd pass count leaves the smoothed result in the wrong "
        "ping-pong buffer"
      );
    }

    const vk::PushConstantRange pushConstantRange {
      .stageFlags = vk::ShaderStageFlagBits::eCompute,
      .offset = 0,
      .size = sizeof(Push)
    };

    const ComputePipelineOptions computePipelineOptions {
      .shaders {
        .computeShader = "assets/shaders/compute/DeltaMush.comp.spv",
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

  void DeltaMushPipeline::bind(const CommandBuffer& commandBuffer) const
  {
    commandBuffer.bindPipeline(vk::PipelineBindPoint::eCompute, ComputePipeline::m_pipeline);
  }

  uint32_t DeltaMushPipeline::getIterations() const
  {
    return m_iterations;
  }

  void DeltaMushPipeline::dispatch(const CommandBuffer& commandBuffer,
                                   const vk::DescriptorSet descriptorSet,
                                   const uint32_t vertexCount,
                                   const Mode mode) const
  {
    commandBuffer.bindDescriptorSets(
      vk::PipelineBindPoint::eCompute,
      ComputePipeline::m_pipelineLayout,
      0,
      { descriptorSet }
    );

    const Push push {
      .vertexCount = vertexCount,
      .mode = static_cast<uint32_t>(mode)
    };

    commandBuffer.pushConstants(*ComputePipeline::m_pipelineLayout,
                                 vk::ShaderStageFlagBits::eCompute, 0, push);

    commandBuffer.dispatch((vertexCount + GROUP_SIZE - 1) / GROUP_SIZE, 1, 1);
  }

} // namespace vke
