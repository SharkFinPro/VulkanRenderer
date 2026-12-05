#include "GraphicsPipeline.h"
#include "components/commandBuffer/CommandBuffer.h"
#include "components/logicalDevice/LogicalDevice.h"
#include "components/physicalDevice/PhysicalDevice.h"

namespace vke {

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
    const auto shaderStages = graphicsPipelineOptions.shaders.getShaderStages(shaderModules);

    const bool hasColorFormat = graphicsPipelineOptions.colorFormat != vk::Format::eUndefined;

    vk::PipelineRenderingCreateInfo pipelineRenderingCreateInfo {
      .colorAttachmentCount = static_cast<uint32_t>(hasColorFormat),
      .pColorAttachmentFormats = hasColorFormat ? &graphicsPipelineOptions.colorFormat : nullptr,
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