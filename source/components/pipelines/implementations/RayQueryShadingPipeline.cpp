#include "RayQueryShadingPipeline.h"
#include "components/commandBuffer/CommandBuffer.h"
#include "components/logicalDevice/LogicalDevice.h"
#include "components/renderingManager/Deferred.h"

namespace vke {

  namespace {

    // local_size_x and local_size_y of the shader
    constexpr uint32_t s_groupSize = 8;

  } // namespace

  RayQueryShadingPipeline::RayQueryShadingPipeline(const std::shared_ptr<LogicalDevice>& logicalDevice,
                                                   const vk::DescriptorSetLayout rayTracingLayout,
                                                   const vk::DescriptorSetLayout lightingLayout,
                                                   const vk::DescriptorSetLayout outputLayout,
                                                   const vk::DescriptorSetLayout gbufferLayout)
  {
    ComputePipelineOptions options {
      .shaders {
        .computeShader = gbufferLayout ? "assets/shaders/rayTracing/RayQueryShading.comp.spv"
                                       : "assets/shaders/rayTracing/RayQueryPrimaryShading.comp.spv"
      },
      .descriptorSetLayouts { rayTracingLayout, lightingLayout, outputLayout }
    };

    if (gbufferLayout)
    {
      options.descriptorSetLayouts.push_back(gbufferLayout);
      options.pushConstantRanges.push_back({
        .stageFlags = vk::ShaderStageFlagBits::eCompute,
        .offset = 0,
        .size = sizeof(DeferredLightingPush)
      });
    }

    createPipeline(logicalDevice, options);

    setDebugName(*logicalDevice, gbufferLayout ? "rayQueryShading" : "rayQueryPrimaryShading");
  }

  void RayQueryShadingPipeline::record(const CommandBuffer& commandBuffer,
                                       const RayQueryShadingSets& sets,
                                       const DeferredLightingPush* push,
                                       const vk::Extent2D extent) const
  {
    commandBuffer.bindPipeline(vk::PipelineBindPoint::eCompute, m_pipeline);
    commandBuffer.bindDescriptorSets(vk::PipelineBindPoint::eCompute, m_pipelineLayout, 0,
                                     { sets.rayTracing, sets.lighting, sets.output });

    if (push)
    {
      commandBuffer.bindDescriptorSets(vk::PipelineBindPoint::eCompute, m_pipelineLayout, 3, { sets.gbuffer });
      commandBuffer.pushConstants<DeferredLightingPush>(m_pipelineLayout, vk::ShaderStageFlagBits::eCompute, 0, *push);
    }

    commandBuffer.dispatch((extent.width + s_groupSize - 1) / s_groupSize,
                           (extent.height + s_groupSize - 1) / s_groupSize, 1);
  }

} // namespace vke
