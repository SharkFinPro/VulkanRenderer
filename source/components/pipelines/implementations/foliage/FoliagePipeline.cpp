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

  namespace {

    // The scene pass: alpha blended, with alpha to coverage when multisampled, drawn with Foliage.frag
    GraphicsPipelineOptions createRasterOptions(const std::shared_ptr<LogicalDevice>& logicalDevice,
                                                const FoliagePipelineOptions& options,
                                                const vk::DescriptorSetLayout foliageLayout,
                                                const vk::DescriptorSetLayout lightingLayout)
    {
      return {
        .shaders {
          .vertexShader = options.vertexShader,
          .fragmentShader = "assets/shaders/foliage/Foliage.frag.spv"
        },
        .states {
          .colorBlendState = gps::colorBlendStateTransparent,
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
        .descriptorSetLayouts { foliageLayout, lightingLayout }
      };
    }

    // The velocity pass has no blending and no alpha to coverage: it cuts the leaf out in the shader instead
    GraphicsPipelineOptions createVelocityOptions(const FoliagePipelineOptions& options,
                                                  const vk::DescriptorSetLayout foliageLayout,
                                                  const vk::DescriptorSetLayout lightingLayout,
                                                  const vk::DescriptorSetLayout velocityLayout)
    {
      return {
        .shaders {
          .vertexShader = options.velocityVertexShader,
          .fragmentShader = "assets/shaders/foliage/VelocityFoliage.frag.spv"
        },
        .states {
          .colorBlendState = gps::colorBlendState,
          .depthStencilState = gps::depthStencilState,
          .dynamicState = gps::dynamicState,
          .inputAssemblyState = gps::inputAssemblyStateTriangleStrip,
          .multisampleState = gps::multisampleStateNone,
          .rasterizationState = gps::rasterizationStateNoCull,
          .vertexInputState = gps::vertexInputStateRaw,
          .viewportState = gps::viewportState
        },
        .pushConstantRanges {
          {
            .stageFlags = vk::ShaderStageFlagBits::eVertex,
            .offset = 0,
            .size = options.velocityPushConstantSize
          }
        },
        .descriptorSetLayouts { foliageLayout, lightingLayout, velocityLayout },
        .colorFormat = velocityFormat
      };
    }

  } // namespace

  FoliagePipeline::FoliagePipeline(const std::shared_ptr<LogicalDevice>& logicalDevice,
                                   const vk::raii::CommandPool& commandPool,
                                   const vk::DescriptorPool descriptorPool,
                                   const std::shared_ptr<DescriptorSet>& lightingDescriptorSet,
                                   const vk::DescriptorSetLayout velocityDescriptorSetLayout,
                                   const FoliagePipelineOptions& options)
    : m_options(options),
      m_transformUniform(std::make_shared<UniformBuffer>(logicalDevice, sizeof(ViewProjectionUniform))),
      m_lightingDescriptorSet(lightingDescriptorSet),
      m_texture(std::make_shared<Texture2D>(logicalDevice, *commandPool, TextureSource { .path = options.texturePath },
                                            vk::SamplerAddressMode::eClampToEdge))
  {
    createDescriptorSet(logicalDevice, descriptorPool);

    const vk::DescriptorSetLayout foliageLayout = m_foliageDescriptorSet->getDescriptorSetLayout();
    const vk::DescriptorSetLayout lightingLayout = m_lightingDescriptorSet->getDescriptorSetLayout();

    createPipeline(logicalDevice, createRasterOptions(logicalDevice, options, foliageLayout, lightingLayout));

    m_velocityPipeline = std::make_unique<GraphicsPipeline>(
      logicalDevice, createVelocityOptions(options, foliageLayout, lightingLayout, velocityDescriptorSetLayout));

    if (logicalDevice->getPhysicalDevice()->supportsRayTracing())
    {
      m_generator = std::make_unique<FoliageGeneratorPipeline>(logicalDevice, options.generatorShader,
                                                               options.generatorPushConstantSize);
    }
  }

  void FoliagePipeline::recreateScenePipelines(const std::shared_ptr<LogicalDevice>& logicalDevice)
  {
    recreate(logicalDevice, createRasterOptions(logicalDevice, m_options,
                                                m_foliageDescriptorSet->getDescriptorSetLayout(),
                                                m_lightingDescriptorSet->getDescriptorSetLayout()));
  }

  const std::shared_ptr<Texture2D>& FoliagePipeline::getTexture() const
  {
    return m_texture;
  }

  void FoliagePipeline::recordViewUniforms(const RenderInfo& renderInfo) const
  {
    refreshTextureDescriptor(renderInfo.currentFrame);

    const ViewProjectionUniform viewProjection = renderInfo.getJitteredProjectionMatrix() * renderInfo.viewMatrix;

    m_transformUniform->recordUpdate(*renderInfo.commandBuffer, renderInfo.currentFrame, &viewProjection);
  }

  void FoliagePipeline::refreshTextureDescriptor(const uint32_t currentFrame) const
  {
    const uint32_t version = m_texture->getImageVersion();

    if (m_writtenTextureVersions[currentFrame] == version)
    {
      return;
    }

    m_writtenTextureVersions[currentFrame] = version;

    m_foliageDescriptorSet->updateDescriptorSet(currentFrame, [this](const vk::DescriptorSet descriptorSet, size_t)
    {
      return m_texture->getDescriptorSet(1, descriptorSet);
    });
  }

  void FoliagePipeline::beginRendering(const RenderInfo* renderInfo) const
  {
    bind(renderInfo->commandBuffer);

    bindDescriptorSet(renderInfo->commandBuffer, m_foliageDescriptorSet->getDescriptorSet(renderInfo->currentFrame), 0);

    bindDescriptorSet(renderInfo->commandBuffer, m_lightingDescriptorSet->getDescriptorSet(renderInfo->currentFrame), 1);
  }

  void FoliagePipeline::beginVelocityRendering(const RenderInfo* renderInfo,
                                               const vk::DescriptorSet velocityDescriptorSet) const
  {
    m_velocityPipeline->bind(renderInfo->commandBuffer);

    m_velocityPipeline->bindDescriptorSet(renderInfo->commandBuffer,
                                          m_foliageDescriptorSet->getDescriptorSet(renderInfo->currentFrame), 0);

    m_velocityPipeline->bindDescriptorSet(renderInfo->commandBuffer, velocityDescriptorSet, 2);
  }

  const GraphicsPipeline& FoliagePipeline::getVelocityPipeline() const
  {
    return *m_velocityPipeline;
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

    m_writtenTextureVersions.assign(logicalDevice->getMaxFramesInFlight(), m_texture->getImageVersion());
  }

} // namespace vke
