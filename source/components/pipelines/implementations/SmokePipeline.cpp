#include "SmokePipeline.h"
#include "common/GraphicsPipelineStates.h"
#include "components/pipelines/descriptorSets/DescriptorSet.h"
#include "components/assets/particleSystems/SmokeCapacity.h"
#include "components/assets/particleSystems/SmokeSystem.h"
#include "components/commandBuffer/CommandBuffer.h"
#include "components/logicalDevice/LogicalDevice.h"
#include "utilities/ComputeDispatch.h"

namespace vke {

  SmokePipeline::SmokePipeline(const std::shared_ptr<LogicalDevice>& logicalDevice,
                               const std::shared_ptr<DescriptorSet>& lightingDescriptorSet,
                               vk::DescriptorSetLayout smokeSystemDescriptorSetLayout,
                               const vk::DescriptorSetLayout fogDescriptorSetLayout)
  : m_lightingDescriptorSet(lightingDescriptorSet)
  {
    const ComputePipelineOptions computePipelineOptions {
      .shaders {
        .computeShader = "assets/shaders/Smoke.comp.spv",
      },
      .descriptorSetLayouts {
        smokeSystemDescriptorSetLayout
      },
    };

    ComputePipeline::createPipeline(logicalDevice, computePipelineOptions);

    GraphicsPipelineOptions graphicsPipelineOptions {
      .shaders {
        .vertexShader = "assets/shaders/Smoke.vert.spv",
        .fragmentShader = "assets/shaders/Smoke.frag.spv"
      },
      .states {
        .colorBlendState = gps::colorBlendStateTransparent,
        .depthStencilState = gps::depthStencilState,
        .dynamicState = gps::dynamicState,
        .inputAssemblyState = gps::inputAssemblyStatePointList,
        .multisampleState = gps::getMultsampleState(logicalDevice),
        .rasterizationState = gps::rasterizationStateCullBack,
        .vertexInputState = gps::vertexInputStateSmokeParticle,
        .viewportState = gps::viewportState
      },
      .pushConstantRanges {
        {
          .stageFlags = vk::ShaderStageFlagBits::eVertex,
          .offset = 0,
          .size = sizeof(float)
        }
      },
      .descriptorSetLayouts {
        smokeSystemDescriptorSetLayout,
        m_lightingDescriptorSet->getDescriptorSetLayout()
      }
    };

    GraphicsPipeline::createPipeline(logicalDevice, graphicsPipelineOptions);

    graphicsPipelineOptions.shaders.fragmentShader = "assets/shaders/SmokeFogged.frag.spv";
    graphicsPipelineOptions.descriptorSetLayouts.push_back(fogDescriptorSetLayout);

    m_foggedPipeline = std::make_unique<GraphicsPipeline>(logicalDevice, graphicsPipelineOptions);
  }

  void SmokePipeline::compute(const std::shared_ptr<CommandBuffer>& commandBuffer,
                              const uint32_t currentFrame,
                              const std::vector<std::shared_ptr<SmokeSystem>>* systems) const
  {
    commandBuffer->bindPipeline(vk::PipelineBindPoint::eCompute, ComputePipeline::m_pipeline);

    for (const auto& system : *systems)
    {
      commandBuffer->bindDescriptorSets(
        vk::PipelineBindPoint::eCompute,
        ComputePipeline::m_pipelineLayout,
        0,
        { system->getSmokeSystemDescriptorSet()->getDescriptorSet(currentFrame) }
      );

      commandBuffer->dispatch(dispatchGroupCount(system->getNumParticles(), SMOKE_WORKGROUP_SIZE), 1, 1);
    }
  }

  void SmokePipeline::render(const RenderInfo* renderInfo,
                             const std::vector<std::shared_ptr<SmokeSystem>>* systems) const
  {
    const GraphicsPipeline& unfogged = *this;
    const GraphicsPipeline& pipeline = renderInfo->fogSet ? *m_foggedPipeline : unfogged;

    pipeline.bind(renderInfo->commandBuffer);

    pipeline.pushConstants<float>(renderInfo->commandBuffer, vk::ShaderStageFlagBits::eVertex, 0,
                                  renderInfo->pixelScale);

    pipeline.bindDescriptorSet(
      renderInfo->commandBuffer,
      m_lightingDescriptorSet->getDescriptorSet(renderInfo->currentFrame),
      1
    );

    if (renderInfo->fogSet)
    {
      pipeline.bindDescriptorSet(renderInfo->commandBuffer, renderInfo->fogSet, 2);
    }

    constexpr vk::DeviceSize offsets = 0;

    for (const auto& system : *systems)
    {
      pipeline.bindDescriptorSet(
        renderInfo->commandBuffer,
        system->getSmokeSystemDescriptorSet()->getDescriptorSet(renderInfo->currentFrame),
        0
      );

      renderInfo->commandBuffer->bindVertexBuffers(
        0,
        { system->getSmokeSystemShaderStorageBuffer(renderInfo->currentFrame) },
        offsets
      );

      renderInfo->commandBuffer->draw(system->getNumParticles(), 1, 0, 0);
    }
  }

} // namespace vke