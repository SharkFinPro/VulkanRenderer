#include "LinePipeline.h"
#include "common/GraphicsPipelineStates.h"
#include "components/commandBuffer/CommandBuffer.h"
#include "components/logicalDevice/LogicalDevice.h"
#include "utilities/Buffers.h"
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <iostream>

namespace {

  struct LinePC {
    glm::mat4 viewProjection;
    glm::vec2 viewportSize;
    float alphaScale;
    uint32_t viewMask;
    float widthScale;
  };

  vke::GraphicsPipelineOptions createLinePipelineOptions(const std::shared_ptr<vke::LogicalDevice>& logicalDevice,
                                                         const vk::PipelineDepthStencilStateCreateInfo& depthStencilState,
                                                         const vk::DescriptorSetLayout fogDescriptorSetLayout = {})
  {
    namespace gps = vke::gps;

    vke::GraphicsPipelineOptions options {
      .shaders {
        .vertexShader = "assets/shaders/Line.vert.spv",
        .fragmentShader = "assets/shaders/Line.frag.spv"
      },
      .states {
        .colorBlendState = gps::colorBlendStateTransparent,
        .depthStencilState = depthStencilState,
        .dynamicState = gps::dynamicState,
        .inputAssemblyState = gps::inputAssemblyStateTriangleList,
        .multisampleState = gps::getMultsampleState(logicalDevice),
        .rasterizationState = gps::rasterizationStateNoCull,
        .vertexInputState = gps::vertexInputStateLineInstance,
        .viewportState = gps::viewportState
      },
      .pushConstantRanges {
        {
          .stageFlags = vk::ShaderStageFlagBits::eVertex,
          .offset = 0,
          .size = sizeof(LinePC)
        }
      }
    };

    if (fogDescriptorSetLayout)
    {
      options.shaders.fragmentShader = "assets/shaders/LineFogged.frag.spv";
      options.descriptorSetLayouts = { fogDescriptorSetLayout };
    }

    return options;
  }

}

namespace vke {

  LinePipeline::LinePipeline(const std::shared_ptr<LogicalDevice>& logicalDevice,
                             const vk::DescriptorSetLayout fogDescriptorSetLayout)
    : m_fogDescriptorSetLayout(fogDescriptorSetLayout),
      m_testedPipeline(logicalDevice, createLinePipelineOptions(logicalDevice, gps::depthStencilState)),
      m_onTopPipeline(logicalDevice, createLinePipelineOptions(logicalDevice, gps::depthStencilStateNone)),
      m_hiddenPipeline(logicalDevice, createLinePipelineOptions(logicalDevice, gps::depthStencilStateBehind)),
      m_foggedTestedPipeline(
        logicalDevice, createLinePipelineOptions(logicalDevice, gps::depthStencilState, fogDescriptorSetLayout)),
      m_foggedHiddenPipeline(
        logicalDevice, createLinePipelineOptions(logicalDevice, gps::depthStencilStateBehind, fogDescriptorSetLayout))
  {
    createVertexBuffers(logicalDevice);
  }

  void LinePipeline::recreateScenePipelines(const std::shared_ptr<LogicalDevice>& logicalDevice)
  {
    const auto recreate = [&](GraphicsPipeline& pipeline,
                              const vk::PipelineDepthStencilStateCreateInfo& depthStencilState,
                              const vk::DescriptorSetLayout fogLayout) {
      pipeline.recreate(logicalDevice, createLinePipelineOptions(logicalDevice, depthStencilState, fogLayout));
    };

    recreate(m_testedPipeline, gps::depthStencilState, {});
    recreate(m_onTopPipeline, gps::depthStencilStateNone, {});
    recreate(m_hiddenPipeline, gps::depthStencilStateBehind, {});
    recreate(m_foggedTestedPipeline, gps::depthStencilState, m_fogDescriptorSetLayout);
    recreate(m_foggedHiddenPipeline, gps::depthStencilStateBehind, m_fogDescriptorSetLayout);
  }

  void LinePipeline::upload(const uint32_t currentFrame,
                            const LineBatches& lines)
  {
    // Debug drawing must not take an application down, so lines past a mode's slot are
    // dropped (with one warning) instead of throwing mid-frame.
    std::array<size_t, s_debugDepthModeCount>& counts = m_uploadedCounts;

    for (size_t mode = 0; mode < s_debugDepthModeCount; ++mode)
    {
      const auto& batch = lines[mode];

      counts[mode] = std::min(batch.size(), s_maxLines);

      if (counts[mode] < batch.size() && !m_warnedAboutLineLimit)
      {
        m_warnedAboutLineLimit = true;
        std::cerr << "Line limit of " << s_maxLines << " exceeded; extra lines are not drawn" << std::endl;
      }

      if (counts[mode] > 0)
      {
        auto* slot = static_cast<char*>(m_vertexBuffersMapped[currentFrame]) +
                     mode * sizeof(LineInstance) * s_maxLines;

        std::memcpy(slot, batch.data(), sizeof(LineInstance) * counts[mode]);
      }
    }
  }

  void LinePipeline::render(const RenderInfo* renderInfo) const
  {
    const auto tested = m_uploadedCounts[static_cast<size_t>(DebugDepth::tested)];
    const auto xray = m_uploadedCounts[static_cast<size_t>(DebugDepth::xray)];

    const bool fogged = static_cast<bool>(renderInfo->fogSet);
    const GraphicsPipeline& testedPipeline = fogged ? m_foggedTestedPipeline : m_testedPipeline;
    const GraphicsPipeline& hiddenPipeline = fogged ? m_foggedHiddenPipeline : m_hiddenPipeline;

    // Both fogged pipelines have this layout, so the set stays bound across them
    if (fogged && (tested > 0 || xray > 0))
    {
      testedPipeline.bindDescriptorSet(renderInfo->commandBuffer, renderInfo->fogSet, 0);
    }

    // The hidden parts go first, so only the scene's own depth decides what is hidden
    if (xray > 0)
    {
      draw(renderInfo, hiddenPipeline, DebugDepth::xray, xray, s_hiddenAlphaScale);
    }

    if (tested > 0)
    {
      draw(renderInfo, testedPipeline, DebugDepth::tested, tested, 1.0f);
    }

    if (xray > 0)
    {
      draw(renderInfo, testedPipeline, DebugDepth::xray, xray, 1.0f);
    }
  }

  void LinePipeline::renderOnTop(const RenderInfo* renderInfo) const
  {
    const auto onTop = m_uploadedCounts[static_cast<size_t>(DebugDepth::onTop)];

    if (onTop > 0)
    {
      draw(renderInfo, m_onTopPipeline, DebugDepth::onTop, onTop, 1.0f);
    }
  }

  void LinePipeline::draw(const RenderInfo* renderInfo,
                          const GraphicsPipeline& pipeline,
                          const DebugDepth slot,
                          const size_t lineCount,
                          const float alphaScale) const
  {
    pipeline.bind(renderInfo->commandBuffer);

    constexpr vk::DeviceSize offsets = 0;
    renderInfo->commandBuffer->bindVertexBuffers(0, { m_vertexBuffers[renderInfo->currentFrame] }, offsets);

    const LinePC pushConstants {
      .viewProjection = renderInfo->getJitteredProjectionMatrix() * renderInfo->viewMatrix,
      .viewportSize = { static_cast<float>(renderInfo->extent.width), static_cast<float>(renderInfo->extent.height) },
      .alphaScale = alphaScale,
      .viewMask = renderInfo->viewMask.getBits(),
      .widthScale = renderInfo->pixelScale
    };

    pipeline.pushConstants<LinePC>(renderInfo->commandBuffer, vk::ShaderStageFlagBits::eVertex, 0, pushConstants);

    renderInfo->commandBuffer->draw(6, static_cast<uint32_t>(lineCount), 0,
                                    static_cast<uint32_t>(static_cast<size_t>(slot) * s_maxLines));
  }

  void LinePipeline::createVertexBuffers(const std::shared_ptr<LogicalDevice>& logicalDevice)
  {
    const auto maxFramesInFlight = logicalDevice->getMaxFramesInFlight();

    m_vertexBuffers.reserve(maxFramesInFlight);
    m_vertexBuffersMemory.reserve(maxFramesInFlight);
    m_vertexBuffersMapped.resize(maxFramesInFlight);

    for (uint32_t i = 0; i < maxFramesInFlight; i++)
    {
      Buffers::createBuffer(logicalDevice, m_maxVertexBufferSize, vk::BufferUsageFlagBits::eVertexBuffer,
                            vk::MemoryPropertyFlagBits::eHostVisible | vk::MemoryPropertyFlagBits::eHostCoherent,
                            m_vertexBuffers.emplace_back(nullptr),
                            m_vertexBuffersMemory.emplace_back());

      m_vertexBuffersMapped[i] = m_vertexBuffersMemory[i].map();
    }
  }

} // namespace vke