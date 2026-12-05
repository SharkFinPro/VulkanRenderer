#include "FoliagePipeline.h"
#include "components/pipelines/implementations/common/GraphicsPipelineStates.h"
#include "components/pipelines/descriptorSets/DescriptorSet.h"
#include "components/pipelines/uniformBuffers/UniformBuffer.h"
#include "components/assets/textures/Texture2D.h"
#include "components/logicalDevice/LogicalDevice.h"
#include "components/physicalDevice/PhysicalDevice.h"
#include <glm/mat4x4.hpp>
#include <stdexcept>
#include <vector>

namespace {

  using ViewProjectionUniform = glm::mat4;

  const std::vector<vk::DescriptorSetLayoutBinding> foliageLayoutBindings {
    {
      .binding = 0,
      .descriptorType = vk::DescriptorType::eUniformBuffer,
      .descriptorCount = 1,
      .stageFlags = vk::ShaderStageFlagBits::eVertex
    },
    {
      .binding = 1,
      .descriptorType = vk::DescriptorType::eCombinedImageSampler,
      .descriptorCount = 1,
      .stageFlags = vk::ShaderStageFlagBits::eFragment
    }
  };

}

namespace vke {

  FoliagePipeline::FoliagePipeline(const std::shared_ptr<LogicalDevice>& logicalDevice,
                                   const vk::raii::CommandPool& commandPool,
                                   const vk::DescriptorPool descriptorPool,
                                   const std::shared_ptr<DescriptorSet>& lightingDescriptorSet,
                                   const FoliagePipelineOptions& options)
    : m_transformUniform(std::make_shared<UniformBuffer>(logicalDevice, sizeof(ViewProjectionUniform))),
      m_lightingDescriptorSet(lightingDescriptorSet),
      m_texture(std::make_shared<Texture2D>(logicalDevice, *commandPool, options.texturePath.c_str(),
                                            vk::SamplerAddressMode::eClampToEdge))
  {
    createDescriptorSet(logicalDevice, descriptorPool);

    const GraphicsPipelineOptions graphicsPipelineOptions {
      .shaders {
        .vertexShader = options.vertexShader,
        .fragmentShader = "assets/shaders/foliage/Foliage.frag.spv"
      },
      .states {
        .colorBlendState = gps::colorBlendStateFoliage,
        .depthStencilState = gps::depthStencilState,
        .dynamicState = gps::dynamicState,
        .inputAssemblyState = gps::inputAssemblyStateTriangleStrip,
        .multisampleState = gps::getMultsampleStateAlpha(logicalDevice),
        .rasterizationState = gps::rasterizationStateNoCull,
        .vertexInputState = gps::vertexInputStateRaw,
        .viewportState = gps::viewportState
      },
      .pushConstantRanges {
        {
          .stageFlags = vk::ShaderStageFlagBits::eVertex,
          .offset = 0,
          .size = options.pushConstantSize
        }
      },
      .descriptorSetLayouts {
        m_foliageDescriptorSet->getDescriptorSetLayout(),
        m_lightingDescriptorSet->getDescriptorSetLayout()
      }
    };

    createPipeline(logicalDevice, graphicsPipelineOptions);

    if (logicalDevice->getPhysicalDevice()->supportsRayTracing())
    {
      m_generator = std::make_unique<FoliageGeneratorPipeline>(logicalDevice, options.generatorShader,
                                                               options.generatorPushConstantSize);
    }
  }

  const std::shared_ptr<Texture2D>& FoliagePipeline::getTexture() const
  {
    return m_texture;
  }

  void FoliagePipeline::recordViewUniforms(const RenderInfo& renderInfo) const
  {
    const ViewProjectionUniform viewProjection = renderInfo.getProjectionMatrix() * renderInfo.viewMatrix;

    m_transformUniform->recordUpdate(*renderInfo.commandBuffer, renderInfo.currentFrame, &viewProjection);
  }

  void FoliagePipeline::beginRendering(const RenderInfo* renderInfo) const
  {
    bind(renderInfo->commandBuffer);

    bindDescriptorSet(renderInfo->commandBuffer, m_foliageDescriptorSet->getDescriptorSet(renderInfo->currentFrame), 0);

    bindDescriptorSet(renderInfo->commandBuffer, m_lightingDescriptorSet->getDescriptorSet(renderInfo->currentFrame), 1);
  }

  const FoliageGeneratorPipeline& FoliagePipeline::getGenerator() const
  {
    if (!m_generator)
    {
      throw std::logic_error("FoliagePipeline: no generator without ray tracing support");
    }

    return *m_generator;
  }

  void FoliagePipeline::createDescriptorSet(const std::shared_ptr<LogicalDevice>& logicalDevice,
                                            const vk::DescriptorPool descriptorPool)
  {
    m_foliageDescriptorSet = std::make_shared<DescriptorSet>(logicalDevice, descriptorPool, foliageLayoutBindings);
    m_foliageDescriptorSet->updateDescriptorSets([this](const vk::DescriptorSet descriptorSet, const size_t frame)
    {
      std::vector descriptorWrites{{
        m_transformUniform->getDescriptorSet(0, descriptorSet, frame),
        m_texture->getDescriptorSet(1, descriptorSet)
      }};

      return descriptorWrites;
    });
  }

} // namespace vke
