#ifndef VKE_PIPELINECONFIGGBUFFER_H
#define VKE_PIPELINECONFIGGBUFFER_H

#include "PipelineConfigVelocity.h"
#include "components/pipelines/implementations/common/GraphicsPipelineStates.h"
#include "components/pipelines/GraphicsPipeline.h"
#include "components/renderingManager/Deferred.h"
#include "components/renderingManager/GBuffer.h"
#include "components/renderingManager/RenderTargetFormats.h"
#include <vulkan/vulkan_raii.hpp>

// The G-buffer pipelines: single sample, the velocity image and the three G-buffer images as color attachments, the
// depth test and culling of the main pipelines they stand for. They take the velocity pipelines' sets (scene at 0,
// velocity at 2) with the main pipeline's material set at 1. The lighting pass that reads them is here too.
namespace vke::PipelineConfig {

  inline void useGBufferAttachments(GraphicsPipelineOptions& options,
                                    const LightingSpace space)
  {
    options.states.colorBlendState = gps::colorBlendStateGBuffer;
    options.colorFormat = velocityFormat;
    options.additionalColorFormats = { gbufferColorFormat(space), gbufferSpecularFormat(space), gbufferNormalFormat };
  }

  // The object pipeline's surfaces: back faces culled
  inline GraphicsPipelineOptions createGBufferObjectPipelineOptions(const vk::DescriptorSetLayout sceneLayout,
                                                                    const vk::DescriptorSetLayout materialLayout,
                                                                    const vk::DescriptorSetLayout velocityLayout,
                                                                    const LightingSpace space)
  {
    auto options = createVelocityObjectCullBackPipelineOptions(sceneLayout, materialLayout, velocityLayout);

    options.shaders.vertexShader = "assets/shaders/renderObject/GBufferObject.vert.spv";
    options.shaders.fragmentShader = "assets/shaders/renderObject/GBufferObject.frag.spv";
    options.states.vertexInputState = gps::vertexInputStateVertexAndMotion;
    useGBufferAttachments(options, space);

    return options;
  }

  // The same for a ray traced view, whose compute shading also reads the reflectivity
  inline GraphicsPipelineOptions createGBufferObjectTracedPipelineOptions(const vk::DescriptorSetLayout sceneLayout,
                                                                          const vk::DescriptorSetLayout materialLayout,
                                                                          const vk::DescriptorSetLayout velocityLayout,
                                                                          const LightingSpace space)
  {
    auto options = createGBufferObjectPipelineOptions(sceneLayout, materialLayout, velocityLayout, space);

    options.shaders.vertexShader = "assets/shaders/renderObject/GBufferObjectTraced.vert.spv";
    options.shaders.fragmentShader = "assets/shaders/renderObject/GBufferObjectTraced.frag.spv";

    return options;
  }

  // Volume surfaces: both sides, with the surface's palette at set 1
  inline GraphicsPipelineOptions createGBufferVolumeSurfacePipelineOptions(const vk::DescriptorSetLayout sceneLayout,
                                                                           const vk::DescriptorSetLayout paletteLayout,
                                                                           const vk::DescriptorSetLayout velocityLayout,
                                                                           const LightingSpace space)
  {
    auto options = createVelocityObjectPipelineOptions(sceneLayout, paletteLayout, velocityLayout);

    options.shaders.vertexShader = "assets/shaders/volumeSurface/GBufferVolumeSurface.vert.spv";
    options.shaders.fragmentShader = "assets/shaders/volumeSurface/GBufferVolumeSurface.frag.spv";
    options.states.vertexInputState = gps::vertexInputStateVolumeVertex;
    useGBufferAttachments(options, space);

    return options;
  }

  // The G-buffer debug views: a fullscreen pass writing the display image from the G-buffer's set
  inline GraphicsPipelineOptions createGBufferDebugPipelineOptions(const vk::DescriptorSetLayout gbufferLayout)
  {
    auto options = createVelocityDebugPipelineOptions(gbufferLayout);

    options.shaders.fragmentShader = "assets/shaders/post/GBufferDebug.frag.spv";
    options.pushConstantRanges = {
      {
        .stageFlags = vk::ShaderStageFlagBits::eFragment,
        .offset = 0,
        .size = sizeof(GBufferDebugPush)
      }
    };

    return options;
  }

  // The deferred lighting pass (lighting/DeferredLighting.frag): a fullscreen pass in the scene pass that
  // writes color and depth, reading the G-buffer at set 0 and the lighting set at set 1
  inline GraphicsPipelineOptions createDeferredLightingPipelineOptions(
    const std::shared_ptr<LogicalDevice>& logicalDevice,
    const vk::DescriptorSetLayout gbufferLayout,
    const vk::DescriptorSetLayout lightingLayout)
  {
    return {
      .shaders {
        .vertexShader = "assets/shaders/Outline.vert.spv",
        .fragmentShader = "assets/shaders/lighting/DeferredLighting.frag.spv"
      },
      .states {
        .colorBlendState = gps::colorBlendState,
        .depthStencilState = gps::depthStencilStateWriteAlways,
        .dynamicState = gps::dynamicState,
        .inputAssemblyState = gps::inputAssemblyStateTriangleList,
        .multisampleState = gps::getMultsampleState(logicalDevice),
        .rasterizationState = gps::rasterizationStateNoCull,
        .vertexInputState = gps::vertexInputStateRaw,
        .viewportState = gps::viewportState
      },
      .pushConstantRanges {
        {
          .stageFlags = vk::ShaderStageFlagBits::eFragment,
          .offset = 0,
          .size = sizeof(DeferredLightingPush)
        }
      },
      .descriptorSetLayouts {
        gbufferLayout,
        lightingLayout
      }
    };
  }

} // namespace vke::PipelineConfig

#endif //VKE_PIPELINECONFIGGBUFFER_H
