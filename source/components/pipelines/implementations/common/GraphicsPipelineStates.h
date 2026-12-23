#ifndef VKE_GRAPHICSPIPELINESTATES_H
#define VKE_GRAPHICSPIPELINESTATES_H

#include "components/pipelines/implementations/vertexInputs/Instance2D.h"
#include "components/pipelines/implementations/vertexInputs/LineInstance.h"
#include "components/pipelines/implementations/vertexInputs/Particle.h"
#include "components/pipelines/implementations/vertexInputs/Vertex.h"
#include "components/pipelines/implementations/vertexInputs/SmokeParticle.h"
#include "components/pipelines/implementations/vertexInputs/VolumeVertexInput.h"
#include "components/logicalDevice/LogicalDevice.h"
#include "components/physicalDevice/PhysicalDevice.h"
#include <vulkan/vulkan_raii.hpp>
#include <array>
#include <memory>

namespace vke::gps {

  inline vk::PipelineColorBlendAttachmentState colorBlendAttachment {
    .blendEnable = vk::False,
    .colorWriteMask = vk::ColorComponentFlagBits::eR | vk::ColorComponentFlagBits::eG |
                      vk::ColorComponentFlagBits::eB | vk::ColorComponentFlagBits::eA
  };

  inline vk::PipelineColorBlendStateCreateInfo colorBlendState {
    .logicOpEnable = vk::False,
    .logicOp = vk::LogicOp::eCopy,
    .attachmentCount = 1,
    .pAttachments = &colorBlendAttachment,
    .blendConstants = {{ 0.0f, 0.0f, 0.0f, 0.0f }}
  };

  // Adds the output onto what the attachment holds
  inline vk::PipelineColorBlendAttachmentState colorBlendAttachmentAdditive {
    .blendEnable = vk::True,
    .srcColorBlendFactor = vk::BlendFactor::eOne,
    .dstColorBlendFactor = vk::BlendFactor::eOne,
    .colorBlendOp = vk::BlendOp::eAdd,
    .srcAlphaBlendFactor = vk::BlendFactor::eOne,
    .dstAlphaBlendFactor = vk::BlendFactor::eOne,
    .alphaBlendOp = vk::BlendOp::eAdd,
    .colorWriteMask = vk::ColorComponentFlagBits::eR | vk::ColorComponentFlagBits::eG |
                      vk::ColorComponentFlagBits::eB | vk::ColorComponentFlagBits::eA
  };

  inline vk::PipelineColorBlendStateCreateInfo colorBlendStateAdditive {
    .logicOpEnable = vk::False,
    .logicOp = vk::LogicOp::eCopy,
    .attachmentCount = 1,
    .pAttachments = &colorBlendAttachmentAdditive,
    .blendConstants = {{ 0.0f, 0.0f, 0.0f, 0.0f }}
  };

  inline vk::PipelineColorBlendAttachmentState colorBlendAttachmentDots {
    .blendEnable = vk::True,
    .srcColorBlendFactor = vk::BlendFactor::eSrcAlpha,
    .dstColorBlendFactor = vk::BlendFactor::eOneMinusSrcAlpha,
    .colorBlendOp = vk::BlendOp::eAdd,
    .srcAlphaBlendFactor = vk::BlendFactor::eSrcAlpha,
    .dstAlphaBlendFactor = vk::BlendFactor::eOneMinusSrcAlpha,
    .alphaBlendOp = vk::BlendOp::eAdd,
    .colorWriteMask = vk::ColorComponentFlagBits::eR | vk::ColorComponentFlagBits::eG |
                      vk::ColorComponentFlagBits::eB | vk::ColorComponentFlagBits::eA
  };

  inline vk::PipelineColorBlendStateCreateInfo colorBlendStateDots {
    .logicOpEnable = vk::False,
    .logicOp = vk::LogicOp::eCopy,
    .attachmentCount = 1,
    .pAttachments = &colorBlendAttachmentDots,
    .blendConstants = {{ 0.0f, 0.0f, 0.0f, 0.0f }}
  };

  // Blends color by source alpha but keeps the destination's alpha opaque, since the scene image is itself drawn
  // alpha blended into the UI.
  inline vk::PipelineColorBlendAttachmentState colorBlendAttachmentLine {
    .blendEnable = vk::True,
    .srcColorBlendFactor = vk::BlendFactor::eSrcAlpha,
    .dstColorBlendFactor = vk::BlendFactor::eOneMinusSrcAlpha,
    .colorBlendOp = vk::BlendOp::eAdd,
    .srcAlphaBlendFactor = vk::BlendFactor::eOne,
    .dstAlphaBlendFactor = vk::BlendFactor::eOneMinusSrcAlpha,
    .alphaBlendOp = vk::BlendOp::eAdd,
    .colorWriteMask = vk::ColorComponentFlagBits::eR | vk::ColorComponentFlagBits::eG |
                      vk::ColorComponentFlagBits::eB | vk::ColorComponentFlagBits::eA
  };

  inline vk::PipelineColorBlendStateCreateInfo colorBlendStateLine {
    .logicOpEnable = vk::False,
    .logicOp = vk::LogicOp::eCopy,
    .attachmentCount = 1,
    .pAttachments = &colorBlendAttachmentLine,
    .blendConstants = {{ 0.0f, 0.0f, 0.0f, 0.0f }}
  };

  inline vk::PipelineColorBlendAttachmentState colorBlendAttachmentSmoke {
    .blendEnable = vk::True,
    .srcColorBlendFactor = vk::BlendFactor::eSrcAlpha,
    .dstColorBlendFactor = vk::BlendFactor::eOneMinusSrcAlpha,
    .colorBlendOp = vk::BlendOp::eAdd,
    .srcAlphaBlendFactor = vk::BlendFactor::eSrcAlpha,
    .dstAlphaBlendFactor = vk::BlendFactor::eOne,
    .alphaBlendOp = vk::BlendOp::eAdd,
    .colorWriteMask = vk::ColorComponentFlagBits::eR | vk::ColorComponentFlagBits::eG |
                      vk::ColorComponentFlagBits::eB | vk::ColorComponentFlagBits::eA
  };

  inline vk::PipelineColorBlendStateCreateInfo colorBlendStateSmoke {
    .logicOpEnable = vk::False,
    .logicOp = vk::LogicOp::eCopy,
    .attachmentCount = 1,
    .pAttachments = &colorBlendAttachmentSmoke,
    .blendConstants = {{ 0.0f, 0.0f, 0.0f, 0.0f }}
  };

  inline vk::PipelineColorBlendAttachmentState colorBlendAttachmentFoliage {
    .blendEnable = vk::True,
    .srcColorBlendFactor = vk::BlendFactor::eSrcAlpha,
    .dstColorBlendFactor = vk::BlendFactor::eOneMinusSrcAlpha,
    .colorBlendOp = vk::BlendOp::eAdd,
    .srcAlphaBlendFactor = vk::BlendFactor::eOne,
    .dstAlphaBlendFactor = vk::BlendFactor::eZero,
    .alphaBlendOp = vk::BlendOp::eAdd,
    .colorWriteMask = vk::ColorComponentFlagBits::eR | vk::ColorComponentFlagBits::eG |
                      vk::ColorComponentFlagBits::eB | vk::ColorComponentFlagBits::eA
  };

  inline vk::PipelineColorBlendStateCreateInfo colorBlendStateFoliage {
    .logicOpEnable = vk::False,
    .logicOp = vk::LogicOp::eCopy,
    .attachmentCount = 1,
    .pAttachments = &colorBlendAttachmentFoliage,
    .blendConstants = {{ 0.0f, 0.0f, 0.0f, 0.0f }}
  };

  inline vk::PipelineColorBlendStateCreateInfo colorBlendStateShadow {
    .logicOpEnable = vk::False,
    .attachmentCount = 0,
    .pAttachments = nullptr,
    .blendConstants = {{ 0.0f, 0.0f, 0.0f, 0.0f }}
  };

  inline vk::PipelineColorBlendAttachmentState colorBlendAttachmentTransparent {
    .blendEnable = vk::True,
    .srcColorBlendFactor = vk::BlendFactor::eSrcAlpha,
    .dstColorBlendFactor = vk::BlendFactor::eOneMinusSrcAlpha,
    .colorBlendOp = vk::BlendOp::eAdd,
    .srcAlphaBlendFactor = vk::BlendFactor::eOne,
    .dstAlphaBlendFactor = vk::BlendFactor::eOneMinusSrcAlpha,
    .alphaBlendOp = vk::BlendOp::eAdd,
    .colorWriteMask = vk::ColorComponentFlagBits::eR | vk::ColorComponentFlagBits::eG |
                      vk::ColorComponentFlagBits::eB | vk::ColorComponentFlagBits::eA
  };

  inline vk::PipelineColorBlendStateCreateInfo colorBlendStateTransparent {
    .logicOpEnable = vk::False,
    .logicOp = vk::LogicOp::eCopy,
    .attachmentCount = 1,
    .pAttachments = &colorBlendAttachmentTransparent,
    .blendConstants = {{ 0.0f, 0.0f, 0.0f, 0.0f }}
  };

  // Blends the color only, so an overlay leaves the destination's alpha alone.
  inline vk::PipelineColorBlendAttachmentState colorBlendAttachmentOverlay {
    .blendEnable = vk::True,
    .srcColorBlendFactor = vk::BlendFactor::eSrcAlpha,
    .dstColorBlendFactor = vk::BlendFactor::eOneMinusSrcAlpha,
    .colorBlendOp = vk::BlendOp::eAdd,
    .srcAlphaBlendFactor = vk::BlendFactor::eZero,
    .dstAlphaBlendFactor = vk::BlendFactor::eOne,
    .alphaBlendOp = vk::BlendOp::eAdd,
    .colorWriteMask = vk::ColorComponentFlagBits::eR | vk::ColorComponentFlagBits::eG |
                      vk::ColorComponentFlagBits::eB | vk::ColorComponentFlagBits::eA
  };

  inline vk::PipelineColorBlendStateCreateInfo colorBlendStateOverlay {
    .logicOpEnable = vk::False,
    .logicOp = vk::LogicOp::eCopy,
    .attachmentCount = 1,
    .pAttachments = &colorBlendAttachmentOverlay,
    .blendConstants = {{ 0.0f, 0.0f, 0.0f, 0.0f }}
  };

  // The fog's apply pass: the source color (in-scatter) plus the destination scaled by the source alpha
  // (transmittance); the destination's alpha stays.
  inline vk::PipelineColorBlendAttachmentState colorBlendAttachmentFog {
    .blendEnable = vk::True,
    .srcColorBlendFactor = vk::BlendFactor::eOne,
    .dstColorBlendFactor = vk::BlendFactor::eSrcAlpha,
    .colorBlendOp = vk::BlendOp::eAdd,
    .srcAlphaBlendFactor = vk::BlendFactor::eZero,
    .dstAlphaBlendFactor = vk::BlendFactor::eOne,
    .alphaBlendOp = vk::BlendOp::eAdd,
    .colorWriteMask = vk::ColorComponentFlagBits::eR | vk::ColorComponentFlagBits::eG |
                      vk::ColorComponentFlagBits::eB | vk::ColorComponentFlagBits::eA
  };

  inline vk::PipelineColorBlendStateCreateInfo colorBlendStateFog {
    .logicOpEnable = vk::False,
    .logicOp = vk::LogicOp::eCopy,
    .attachmentCount = 1,
    .pAttachments = &colorBlendAttachmentFog,
    .blendConstants = {{ 0.0f, 0.0f, 0.0f, 0.0f }}
  };

  // Adds the source's color weighted by its alpha, so overlapping particles brighten; the destination's alpha stays.
  inline vk::PipelineColorBlendAttachmentState colorBlendAttachmentParticleAdditive {
    .blendEnable = vk::True,
    .srcColorBlendFactor = vk::BlendFactor::eSrcAlpha,
    .dstColorBlendFactor = vk::BlendFactor::eOne,
    .colorBlendOp = vk::BlendOp::eAdd,
    .srcAlphaBlendFactor = vk::BlendFactor::eZero,
    .dstAlphaBlendFactor = vk::BlendFactor::eOne,
    .alphaBlendOp = vk::BlendOp::eAdd,
    .colorWriteMask = vk::ColorComponentFlagBits::eR | vk::ColorComponentFlagBits::eG |
                      vk::ColorComponentFlagBits::eB | vk::ColorComponentFlagBits::eA
  };

  inline vk::PipelineColorBlendStateCreateInfo colorBlendStateParticleAdditive {
    .logicOpEnable = vk::False,
    .logicOp = vk::LogicOp::eCopy,
    .attachmentCount = 1,
    .pAttachments = &colorBlendAttachmentParticleAdditive,
    .blendConstants = {{ 0.0f, 0.0f, 0.0f, 0.0f }}
  };

  inline vk::PipelineDepthStencilStateCreateInfo depthStencilState {
    .depthTestEnable = vk::True,
    .depthWriteEnable = vk::True,
    .depthCompareOp = vk::CompareOp::eLess,
    .depthBoundsTestEnable = vk::False,
    .stencilTestEnable = vk::False,
    .minDepthBounds = 0.0f,
    .maxDepthBounds = 1.0f
  };

  // Tests against the scene's depth without writing it, for blended sprites.
  inline vk::PipelineDepthStencilStateCreateInfo depthStencilStateTestOnly {
    .depthTestEnable = vk::True,
    .depthWriteEnable = vk::False,
    .depthCompareOp = vk::CompareOp::eLess,
    .depthBoundsTestEnable = vk::False,
    .stencilTestEnable = vk::False,
    .minDepthBounds = 0.0f,
    .maxDepthBounds = 1.0f
  };

  // depthStencilState for a reversed depth target (cleared to 0, nearer is greater)
  inline vk::PipelineDepthStencilStateCreateInfo depthStencilStateReversed {
    .depthTestEnable = vk::True,
    .depthWriteEnable = vk::True,
    .depthCompareOp = vk::CompareOp::eGreater,
    .depthBoundsTestEnable = vk::False,
    .stencilTestEnable = vk::False,
    .minDepthBounds = 0.0f,
    .maxDepthBounds = 1.0f
  };

  // Passes where the scene is at or in front of the fragment, the complement of depthStencilState's less test, so a line
  // lying exactly on a surface is drawn dimmed rather than by neither pass
  inline vk::PipelineDepthStencilStateCreateInfo depthStencilStateBehind {
    .depthTestEnable = vk::True,
    .depthWriteEnable = vk::False,
    .depthCompareOp = vk::CompareOp::eGreaterOrEqual,
    .depthBoundsTestEnable = vk::False,
    .stencilTestEnable = vk::False,
    .minDepthBounds = 0.0f,
    .maxDepthBounds = 1.0f
  };

  // Writes depth wherever it is drawn, whatever the scene holds, for a pass that lays down the scene's first depth.
  inline vk::PipelineDepthStencilStateCreateInfo depthStencilStateWriteAlways {
    .depthTestEnable = vk::True,
    .depthWriteEnable = vk::True,
    .depthCompareOp = vk::CompareOp::eAlways,
    .depthBoundsTestEnable = vk::False,
    .stencilTestEnable = vk::False,
    .minDepthBounds = 0.0f,
    .maxDepthBounds = 1.0f
  };

  inline vk::PipelineDepthStencilStateCreateInfo depthStencilStateNone {
    .depthTestEnable = vk::False,
    .depthWriteEnable = vk::False
  };

  inline std::array dynamicStates {
    vk::DynamicState::eViewport,
    vk::DynamicState::eScissor
  };

  inline vk::PipelineDynamicStateCreateInfo dynamicState {
    .dynamicStateCount = static_cast<uint32_t>(dynamicStates.size()),
    .pDynamicStates = dynamicStates.data()
  };

  inline vk::PipelineInputAssemblyStateCreateInfo inputAssemblyStateTriangleList {
    .topology = vk::PrimitiveTopology::eTriangleList,
    .primitiveRestartEnable = vk::False
  };

  inline vk::PipelineInputAssemblyStateCreateInfo inputAssemblyStateTriangleStrip {
    .topology = vk::PrimitiveTopology::eTriangleStrip,
    .primitiveRestartEnable = vk::False
  };

  inline vk::PipelineInputAssemblyStateCreateInfo inputAssemblyStatePointList {
    .topology = vk::PrimitiveTopology::ePointList,
    .primitiveRestartEnable = vk::False
  };

  inline vk::PipelineMultisampleStateCreateInfo getMultsampleState(const std::shared_ptr<LogicalDevice>& logicalDevice)
  {
    return {
      .rasterizationSamples = logicalDevice->getPhysicalDevice()->getMsaaSamples(),
      .sampleShadingEnable = vk::False,
      .minSampleShading = 1.0f,
      .pSampleMask = nullptr,
      .alphaToCoverageEnable = vk::False,
      .alphaToOneEnable = vk::False
    };
  }

  inline vk::PipelineMultisampleStateCreateInfo getMultsampleStateAlpha(const std::shared_ptr<LogicalDevice>& logicalDevice)
  {
    return {
      .rasterizationSamples = logicalDevice->getPhysicalDevice()->getMsaaSamples(),
      .sampleShadingEnable = vk::False,
      .minSampleShading = 1.0f,
      .pSampleMask = nullptr,
      .alphaToCoverageEnable = vk::True,
      .alphaToOneEnable = vk::False
    };
  }

  inline vk::PipelineMultisampleStateCreateInfo multisampleStateNone {
    .rasterizationSamples = vk::SampleCountFlagBits::e1,
    .sampleShadingEnable = vk::False,
    .minSampleShading = 1.0f,
    .pSampleMask = nullptr,
    .alphaToCoverageEnable = vk::False,
    .alphaToOneEnable = vk::False
  };

  inline vk::PipelineRasterizationStateCreateInfo rasterizationStateCullBack {
    .depthClampEnable = vk::False,
    .rasterizerDiscardEnable = vk::False,
    .polygonMode = vk::PolygonMode::eFill,
    .cullMode = vk::CullModeFlagBits::eBack,
    .frontFace = vk::FrontFace::eCounterClockwise,
    .depthBiasEnable = vk::False,
    .lineWidth = 1.0f
  };

  inline vk::PipelineRasterizationStateCreateInfo rasterizationStateNoCull {
    .depthClampEnable = vk::False,
    .rasterizerDiscardEnable = vk::False,
    .polygonMode = vk::PolygonMode::eFill,
    .cullMode = vk::CullModeFlagBits::eNone,
    .frontFace = vk::FrontFace::eCounterClockwise,
    .depthBiasEnable = vk::False,
    .lineWidth = 1.0f
  };

  inline vk::PipelineRasterizationStateCreateInfo rasterizationStateOutline {
    .depthClampEnable = vk::False,
    .rasterizerDiscardEnable = vk::False,
    .polygonMode = vk::PolygonMode::eLine,
    .cullMode = vk::CullModeFlagBits::eNone,
    .frontFace = vk::FrontFace::eCounterClockwise,
    .depthBiasEnable = vk::False,
    .lineWidth = 1.0f
  };

  inline vk::PipelineVertexInputStateCreateInfo vertexInputStateRaw {
    .vertexBindingDescriptionCount = 0,
    .pVertexBindingDescriptions = nullptr,
    .vertexAttributeDescriptionCount = 0,
    .pVertexAttributeDescriptions = nullptr
  };

  inline vk::VertexInputBindingDescription vertexBindingDescription = Vertex::getBindingDescription();
  inline std::array vertexAttributeDescriptions = Vertex::getAttributeDescriptions();

  inline vk::PipelineVertexInputStateCreateInfo vertexInputStateVertex {
    .vertexBindingDescriptionCount = 1,
    .pVertexBindingDescriptions = &vertexBindingDescription,
    .vertexAttributeDescriptionCount = static_cast<uint32_t>(vertexAttributeDescriptions.size()),
    .pVertexAttributeDescriptions = vertexAttributeDescriptions.data()
  };

  inline std::array vertexAttributeDescriptionsPositionOnly = Vertex::getAttributeDescriptionsPositionOnly();

  inline vk::PipelineVertexInputStateCreateInfo vertexInputStateVertexPositionOnly {
    .vertexBindingDescriptionCount = 1,
    .pVertexBindingDescriptions = &vertexBindingDescription,
    .vertexAttributeDescriptionCount = static_cast<uint32_t>(vertexAttributeDescriptionsPositionOnly.size()),
    .pVertexAttributeDescriptions = vertexAttributeDescriptionsPositionOnly.data()
  };

  inline std::array vertexAttributeDescriptionsPositionAndTexCoord = Vertex::getAttributeDescriptionsPositionAndTexCoord();

  inline vk::PipelineVertexInputStateCreateInfo vertexInputStateVertexPositionAndTexCoord {
    .vertexBindingDescriptionCount = 1,
    .pVertexBindingDescriptions = &vertexBindingDescription,
    .vertexAttributeDescriptionCount = static_cast<uint32_t>(vertexAttributeDescriptionsPositionAndTexCoord.size()),
    .pVertexAttributeDescriptions = vertexAttributeDescriptionsPositionAndTexCoord.data()
  };

  inline std::array vertexAttributeDescriptionsPositionAndNormal = Vertex::getAttributeDescriptionsPositionAndNormal();

  inline vk::PipelineVertexInputStateCreateInfo vertexInputStateVertexPositionAndNormal {
    .vertexBindingDescriptionCount = 1,
    .pVertexBindingDescriptions = &vertexBindingDescription,
    .vertexAttributeDescriptionCount = static_cast<uint32_t>(vertexAttributeDescriptionsPositionAndNormal.size()),
    .pVertexAttributeDescriptions = vertexAttributeDescriptionsPositionAndNormal.data()
  };

  inline vk::VertexInputBindingDescription volumeVertexBindingDescription = VolumeVertexInput::getBindingDescription();
  inline std::array volumeVertexAttributeDescriptions = VolumeVertexInput::getAttributeDescriptions();

  inline vk::PipelineVertexInputStateCreateInfo vertexInputStateVolumeVertex {
    .vertexBindingDescriptionCount = 1,
    .pVertexBindingDescriptions = &volumeVertexBindingDescription,
    .vertexAttributeDescriptionCount = static_cast<uint32_t>(volumeVertexAttributeDescriptions.size()),
    .pVertexAttributeDescriptions = volumeVertexAttributeDescriptions.data()
  };

  inline std::array volumeVertexAttributeDescriptionsPositionOnly = VolumeVertexInput::getPositionAttributeDescriptions();

  inline vk::PipelineVertexInputStateCreateInfo vertexInputStateVolumeVertexPositionOnly {
    .vertexBindingDescriptionCount = 1,
    .pVertexBindingDescriptions = &volumeVertexBindingDescription,
    .vertexAttributeDescriptionCount = static_cast<uint32_t>(volumeVertexAttributeDescriptionsPositionOnly.size()),
    .pVertexAttributeDescriptions = volumeVertexAttributeDescriptionsPositionOnly.data()
  };

  inline vk::VertexInputBindingDescription lineInstanceBindingDescription = LineInstance::getBindingDescription();
  inline std::array lineInstanceAttributeDescriptions = LineInstance::getAttributeDescriptions();

  inline vk::PipelineVertexInputStateCreateInfo vertexInputStateLineInstance {
    .vertexBindingDescriptionCount = 1,
    .pVertexBindingDescriptions = &lineInstanceBindingDescription,
    .vertexAttributeDescriptionCount = static_cast<uint32_t>(lineInstanceAttributeDescriptions.size()),
    .pVertexAttributeDescriptions = lineInstanceAttributeDescriptions.data()
  };

  inline vk::VertexInputBindingDescription instance2DBindingDescription = Instance2D::getBindingDescription();
  inline std::array instance2DAttributeDescriptions = Instance2D::getAttributeDescriptions();

  inline vk::PipelineVertexInputStateCreateInfo vertexInputStateInstance2D {
    .vertexBindingDescriptionCount = 1,
    .pVertexBindingDescriptions = &instance2DBindingDescription,
    .vertexAttributeDescriptionCount = static_cast<uint32_t>(instance2DAttributeDescriptions.size()),
    .pVertexAttributeDescriptions = instance2DAttributeDescriptions.data()
  };

  inline vk::VertexInputBindingDescription particleBindingDescription = Particle::getBindingDescription();
  inline std::array particleAttributeDescriptions = Particle::getAttributeDescriptions();

  inline vk::PipelineVertexInputStateCreateInfo vertexInputStateParticle {
    .vertexBindingDescriptionCount = 1,
    .pVertexBindingDescriptions = &particleBindingDescription,
    .vertexAttributeDescriptionCount = static_cast<uint32_t>(particleAttributeDescriptions.size()),
    .pVertexAttributeDescriptions = particleAttributeDescriptions.data()
  };

  inline vk::VertexInputBindingDescription smokeParticleBindingDescription = SmokeParticle::getBindingDescription();
  inline std::array smokeParticleAttributeDescriptions = SmokeParticle::getAttributeDescriptions();

  inline vk::PipelineVertexInputStateCreateInfo vertexInputStateSmokeParticle {
    .vertexBindingDescriptionCount = 1,
    .pVertexBindingDescriptions = &smokeParticleBindingDescription,
    .vertexAttributeDescriptionCount = static_cast<uint32_t>(smokeParticleAttributeDescriptions.size()),
    .pVertexAttributeDescriptions = smokeParticleAttributeDescriptions.data()
  };

  inline vk::PipelineViewportStateCreateInfo viewportState {
    .viewportCount = 1,
    .scissorCount = 1
  };

} // namespace vke::gps

#endif //VKE_GRAPHICSPIPELINESTATES_H