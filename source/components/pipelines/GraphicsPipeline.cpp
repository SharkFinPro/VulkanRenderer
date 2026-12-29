#include "GraphicsPipeline.h"
#include "components/commandBuffer/CommandBuffer.h"
#include "components/logicalDevice/LogicalDevice.h"
#include "components/physicalDevice/PhysicalDevice.h"

namespace vke {

  namespace {

    // Specialization constants 0 and 1 of every stage: two-sided (shaders/common/TwoSided.glsl) and alpha cutout.
    // values must outlive the pipeline's creation, and so must the info returned.
    constexpr std::array s_variantEntries {
      vk::SpecializationMapEntry { .constantID = 0, .offset = 0, .size = sizeof(vk::Bool32) },
      vk::SpecializationMapEntry { .constantID = 1, .offset = sizeof(vk::Bool32), .size = sizeof(vk::Bool32) }
    };

    [[nodiscard]] vk::SpecializationInfo specializationOf(const std::array<vk::Bool32, 2>& values)
    {
      return {
        .mapEntryCount = static_cast<uint32_t>(s_variantEntries.size()),
        .pMapEntries = s_variantEntries.data(),
        .dataSize = sizeof(values),
        .pData = values.data()
      };
    }

    void specialize(std::vector<vk::PipelineShaderStageCreateInfo>& stages, const vk::SpecializationInfo& info)
    {
      for (auto& stage : stages)
      {
        stage.pSpecializationInfo = &info;
      }
    }

    // The formats of the color attachments, in the order of the fragment shader's outputs
    [[nodiscard]] std::vector<vk::Format> colorAttachmentFormats(const GraphicsPipelineOptions& options)
    {
      std::vector<vk::Format> formats;
      if (options.colorFormat != vk::Format::eUndefined)
      {
        formats.push_back(options.colorFormat);
        formats.insert(formats.end(), options.additionalColorFormats.begin(), options.additionalColorFormats.end());
      }

      return formats;
    }

  } // namespace

  GraphicsPipeline::GraphicsPipeline(const std::shared_ptr<LogicalDevice>& logicalDevice,
                                     const GraphicsPipelineOptions& graphicsPipelineOptions)
  {
    createPipeline(logicalDevice, graphicsPipelineOptions);
  }

  void GraphicsPipeline::bind(const std::shared_ptr<CommandBuffer>& commandBuffer) const
  {
    commandBuffer->bindPipeline(vk::PipelineBindPoint::eGraphics, m_pipeline);

    commandBuffer->setDrawTopology(m_topology);
  }

  void GraphicsPipeline::bindDescriptorSet(const std::shared_ptr<CommandBuffer>& commandBuffer,
                                           const vk::DescriptorSet descriptorSet,
                                           const uint32_t location) const
  {
    commandBuffer->bindDescriptorSets(
      vk::PipelineBindPoint::eGraphics,
      m_pipelineLayout,
      location,
      { descriptorSet }
    );
  }

  void GraphicsPipeline::createPipelineLayout(const std::shared_ptr<LogicalDevice>& logicalDevice,
                                              const GraphicsPipelineOptions& graphicsPipelineOptions)
  {
    const vk::PipelineLayoutCreateInfo pipelineLayoutInfo {
      .setLayoutCount = static_cast<uint32_t>(graphicsPipelineOptions.descriptorSetLayouts.size()),
      .pSetLayouts = graphicsPipelineOptions.descriptorSetLayouts.data(),
      .pushConstantRangeCount = static_cast<uint32_t>(graphicsPipelineOptions.pushConstantRanges.size()),
      .pPushConstantRanges = graphicsPipelineOptions.pushConstantRanges.empty() ? nullptr : graphicsPipelineOptions.pushConstantRanges.data()
    };

    m_pipelineLayout = logicalDevice->createPipelineLayout(pipelineLayoutInfo);
  }

  void GraphicsPipeline::createPipeline(const std::shared_ptr<LogicalDevice>& logicalDevice,
                                        const GraphicsPipelineOptions& graphicsPipelineOptions)
  {
    m_topology = graphicsPipelineOptions.states.inputAssemblyState.topology;

    createPipelineLayout(logicalDevice, graphicsPipelineOptions);

    const auto shaderModules = graphicsPipelineOptions.shaders.getShaderModules(logicalDevice);
    auto shaderStages = graphicsPipelineOptions.shaders.getShaderStages(shaderModules);

    // Left at its default otherwise, which compiles the two-sided code out
    const std::array<vk::Bool32, 2> variantValues {
      graphicsPipelineOptions.twoSided ? vk::True : vk::False,
      graphicsPipelineOptions.alphaCutout ? vk::True : vk::False
    };
    const vk::SpecializationInfo variantSpecialization = specializationOf(variantValues);

    if (graphicsPipelineOptions.twoSided || graphicsPipelineOptions.alphaCutout)
    {
      specialize(shaderStages, variantSpecialization);
    }

    const std::vector<vk::Format> colorFormats = colorAttachmentFormats(graphicsPipelineOptions);

    vk::PipelineRenderingCreateInfo pipelineRenderingCreateInfo {
      .colorAttachmentCount = static_cast<uint32_t>(colorFormats.size()),
      .pColorAttachmentFormats = colorFormats.data(),
      .depthAttachmentFormat = !graphicsPipelineOptions.hasDepthAttachment
                                 ? vk::Format::eUndefined
                                 : graphicsPipelineOptions.depthFormat != vk::Format::eUndefined
                                   ? graphicsPipelineOptions.depthFormat
                                   : logicalDevice->getPhysicalDevice()->findDepthFormat()
    };

    const vk::GraphicsPipelineCreateInfo pipelineInfo {
      .pNext = &pipelineRenderingCreateInfo,
      .stageCount = static_cast<uint32_t>(shaderStages.size()),
      .pStages = shaderStages.data(),
      .pVertexInputState = &graphicsPipelineOptions.states.vertexInputState,
      .pInputAssemblyState = &graphicsPipelineOptions.states.inputAssemblyState,
      .pTessellationState = &graphicsPipelineOptions.states.tessellationState,
      .pViewportState = &graphicsPipelineOptions.states.viewportState,
      .pRasterizationState = &graphicsPipelineOptions.states.rasterizationState,
      .pMultisampleState = &graphicsPipelineOptions.states.multisampleState,
      .pDepthStencilState = &graphicsPipelineOptions.states.depthStencilState,
      .pColorBlendState = &graphicsPipelineOptions.states.colorBlendState,
      .pDynamicState = &graphicsPipelineOptions.states.dynamicState,
      .layout = *m_pipelineLayout,
      .renderPass = nullptr,
      .subpass = 0,
      .basePipelineHandle = nullptr,
      .basePipelineIndex = -1
    };

    m_pipeline = logicalDevice->createPipeline(pipelineInfo);
  }

} // namespace vke