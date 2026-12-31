#ifndef VULKANPROJECT_PIPELINECONFIG_H
#define VULKANPROJECT_PIPELINECONFIG_H

#include "components/pipelines/implementations/common/GraphicsPipelineStates.h"
#include "components/pipelines/GraphicsPipeline.h"
#include "components/lighting/lights/LightTiles.h"
#include "components/renderingManager/Bloom.h"
#include "components/renderingManager/Exposure.h"
#include "components/renderingManager/Temporal.h"
#include "components/renderingManager/renderer3D/Renderer3D.h"
#include "components/renderingManager/renderer3D/Renderer3DPushConstants.h"
#include <utility>
#include <vector>

namespace vke::PipelineConfig {

  inline GraphicsPipelineOptions createGridPipelineOptions(const std::shared_ptr<LogicalDevice>& logicalDevice,
                                                           const char* fragmentShader = "assets/shaders/Grid.frag.spv",
                                                           std::vector<vk::DescriptorSetLayout> setLayouts = {})
  {
    return {
      .shaders {
        .vertexShader = "assets/shaders/Grid.vert.spv",
        .fragmentShader = fragmentShader
      },
      .states {
        .colorBlendState = gps::colorBlendStateTransparent,
        .depthStencilState = gps::depthStencilState,
        .dynamicState = gps::dynamicState,
        .inputAssemblyState = gps::inputAssemblyStateTriangleStrip,
        .multisampleState = gps::getMultsampleState(logicalDevice),
        .rasterizationState = gps::rasterizationStateNoCull,
        .vertexInputState = gps::vertexInputStateRaw,
        .viewportState = gps::viewportState
      },
      .pushConstantRanges {
        {
          .stageFlags = vk::ShaderStageFlagBits::eVertex | vk::ShaderStageFlagBits::eFragment,
          .offset = 0,
          .size = sizeof(GridPushConstant)
        }
      },
      .descriptorSetLayouts = std::move(setLayouts)
    };
  }

  inline GraphicsPipelineOptions createOffscreenToSwapchainPipelineOptions(
    const vk::DescriptorSetLayout offscreenImageDescriptorSetLayout,
    const vk::Format swapchainImageFormat)
  {
    return {
      .shaders {
        .vertexShader = "assets/shaders/OffscreenToSwapchain.vert.spv",
        .fragmentShader = "assets/shaders/OffscreenToSwapchain.frag.spv"
      },
      .states {
        .colorBlendState = gps::colorBlendState,
        .depthStencilState = gps::depthStencilStateNone,
        .dynamicState = gps::dynamicState,
        .inputAssemblyState = gps::inputAssemblyStateTriangleStrip,
        .multisampleState = gps::multisampleStateNone,
        .rasterizationState = gps::rasterizationStateNoCull,
        .vertexInputState = gps::vertexInputStateRaw,
        .viewportState = gps::viewportState
      },
      .descriptorSetLayouts {
        offscreenImageDescriptorSetLayout
      },
      .colorFormat = swapchainImageFormat,
      .hasDepthAttachment = false
    };
  }

  // A fullscreen triangle (Outline.vert) into one single-sample color attachment, without depth
  inline GraphicsPipelineOptions createFullscreenPassPipelineOptions(
    const char* fragmentShader,
    const vk::PipelineColorBlendStateCreateInfo& colorBlendState,
    std::vector<vk::DescriptorSetLayout> descriptorSetLayouts,
    const uint32_t pushConstantSize,
    const vk::Format colorFormat)
  {
    return {
      .shaders {
        .vertexShader = "assets/shaders/Outline.vert.spv",
        .fragmentShader = fragmentShader
      },
      .states {
        .colorBlendState = colorBlendState,
        .depthStencilState = gps::depthStencilStateNone,
        .dynamicState = gps::dynamicState,
        .inputAssemblyState = gps::inputAssemblyStateTriangleList,
        .multisampleState = gps::multisampleStateNone,
        .rasterizationState = gps::rasterizationStateNoCull,
        .vertexInputState = gps::vertexInputStateRaw,
        .viewportState = gps::viewportState
      },
      .pushConstantRanges {
        {
          .stageFlags = vk::ShaderStageFlagBits::eFragment,
          .offset = 0,
          .size = pushConstantSize
        }
      },
      .descriptorSetLayouts = std::move(descriptorSetLayouts),
      .colorFormat = colorFormat,
      .hasDepthAttachment = false
    };
  }

  // Scales the scene color by the exposure and maps it to the display image, a single-sample pass without depth. Set 0
  // is the scene image, set 1 the view's exposure set, of which only the exposure buffer is read, set 2 the blue noise.
  inline GraphicsPipelineOptions createTonemapPipelineOptions(
    const vk::DescriptorSetLayout sceneImageDescriptorSetLayout,
    const vk::DescriptorSetLayout exposureDescriptorSetLayout,
    const vk::DescriptorSetLayout blueNoiseDescriptorSetLayout)
  {
    return createFullscreenPassPipelineOptions("assets/shaders/post/Tonemap.frag.spv", gps::colorBlendState,
                                               { sceneImageDescriptorSetLayout, exposureDescriptorSetLayout,
                                                 blueNoiseDescriptorSetLayout },
                                               sizeof(TonemapPush), displayColorFormat);
  }

  // The tonemap with the view's bloom added before the operator: sets 0 to 2 as the tonemap's, set 3 the bloom's
  // first level
  inline GraphicsPipelineOptions createTonemapBloomPipelineOptions(
    const vk::DescriptorSetLayout sceneImageDescriptorSetLayout,
    const vk::DescriptorSetLayout exposureDescriptorSetLayout,
    const vk::DescriptorSetLayout blueNoiseDescriptorSetLayout,
    const vk::DescriptorSetLayout bloomLevelDescriptorSetLayout)
  {
    return createFullscreenPassPipelineOptions("assets/shaders/post/TonemapBloom.frag.spv", gps::colorBlendState,
                                               { sceneImageDescriptorSetLayout, exposureDescriptorSetLayout,
                                                 blueNoiseDescriptorSetLayout, bloomLevelDescriptorSetLayout },
                                               sizeof(TonemapBloomPush), displayColorFormat);
  }

  // The temporal resolve: the chain's image (set 0), the history the last frame wrote (set 1), the view's velocity and
  // depth (set 2) and the view's exposure set (set 3, of which only the exposure buffer is read) into one history
  // image, which is sceneColorFormat like the image it replaces in the chain
  inline GraphicsPipelineOptions createTemporalResolvePipelineOptions(
    const vk::DescriptorSetLayout sceneImageDescriptorSetLayout,
    const vk::DescriptorSetLayout velocityImagesDescriptorSetLayout,
    const vk::DescriptorSetLayout exposureDescriptorSetLayout)
  {
    return createFullscreenPassPipelineOptions("assets/shaders/post/TemporalResolve.frag.spv", gps::colorBlendState,
                                               { sceneImageDescriptorSetLayout, sceneImageDescriptorSetLayout,
                                                 velocityImagesDescriptorSetLayout, exposureDescriptorSetLayout },
                                               sizeof(TemporalResolvePush), sceneColorFormat);
  }

  // The fog's apply draw, blended over the opaque scene in the scene pass, its depth left alone. Set 0 is
  // the view's fog set.
  inline GraphicsPipelineOptions createFogApplyPipelineOptions(const std::shared_ptr<LogicalDevice>& logicalDevice,
                                                               const vk::DescriptorSetLayout fogDescriptorSetLayout)
  {
    GraphicsPipelineOptions options = createFullscreenPassPipelineOptions(
      "assets/shaders/post/FogApply.frag.spv", gps::colorBlendStateFog, { fogDescriptorSetLayout }, 0,
      sceneColorFormat);

    // It reads everything from its set
    options.pushConstantRanges.clear();
    options.states.multisampleState = gps::getMultsampleState(logicalDevice);
    options.hasDepthAttachment = true;

    return options;
  }

  // The light tile debug views into the display image: the scene image at set 0, the velocity images, for their depth,
  // at set 1, and the light tile buffer at set 2
  inline GraphicsPipelineOptions createLightTileDebugPipelineOptions(
    const vk::DescriptorSetLayout sceneImageDescriptorSetLayout,
    const vk::DescriptorSetLayout velocityImagesDescriptorSetLayout,
    const vk::DescriptorSetLayout lightTileDescriptorSetLayout)
  {
    return createFullscreenPassPipelineOptions(
      "assets/shaders/post/LightTileDebug.frag.spv", gps::colorBlendState,
      { sceneImageDescriptorSetLayout, velocityImagesDescriptorSetLayout, lightTileDescriptorSetLayout },
      sizeof(LightTileDebugPush), displayColorFormat);
  }

  // Bloom prefilter: the exposed, thresholded scene image into level 0. Set 0 is the image, set 1 the exposure set.
  inline GraphicsPipelineOptions createBloomPrefilterPipelineOptions(
    const vk::DescriptorSetLayout sceneImageDescriptorSetLayout,
    const vk::DescriptorSetLayout exposureDescriptorSetLayout,
    const vk::Format bloomFormat)
  {
    return createFullscreenPassPipelineOptions("assets/shaders/post/BloomPrefilter.frag.spv", gps::colorBlendState,
                                               { sceneImageDescriptorSetLayout, exposureDescriptorSetLayout },
                                               sizeof(BloomPrefilterPush), bloomFormat);
  }

  // Bloom downsample: one level into the next, from set 0
  inline GraphicsPipelineOptions createBloomDownsamplePipelineOptions(
    const vk::DescriptorSetLayout bloomLevelDescriptorSetLayout,
    const vk::Format bloomFormat)
  {
    return createFullscreenPassPipelineOptions("assets/shaders/post/BloomDownsample.frag.spv", gps::colorBlendState,
                                               { bloomLevelDescriptorSetLayout }, sizeof(BloomDownsamplePush),
                                               bloomFormat);
  }

  // Bloom upsample: one level, from set 0, added onto the one above it
  inline GraphicsPipelineOptions createBloomUpsamplePipelineOptions(
    const vk::DescriptorSetLayout bloomLevelDescriptorSetLayout,
    const vk::Format bloomFormat)
  {
    return createFullscreenPassPipelineOptions("assets/shaders/post/BloomUpsample.frag.spv",
                                               gps::colorBlendStateAdditive, { bloomLevelDescriptorSetLayout },
                                               sizeof(BloomUpsamplePush), bloomFormat);
  }

  // Draws the ray traced color and depth into the scene pass.
  inline GraphicsPipelineOptions createRayTracingCompositePipelineOptions(const std::shared_ptr<LogicalDevice>& logicalDevice,
                                                                          const vk::DescriptorSetLayout rayTracingImagesDescriptorSetLayout)
  {
    return {
      .shaders {
        .vertexShader = "assets/shaders/Outline.vert.spv",
        .fragmentShader = "assets/shaders/RayTracingComposite.frag.spv"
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
      .descriptorSetLayouts {
        rayTracingImagesDescriptorSetLayout
      }
    };
  }

  // The composite without the traced depth, for frames where nothing drawn after it tests depth. Depth written from the
  // shader differs at every pixel, so the hardware can't compress it and stores every sample in full.
  inline GraphicsPipelineOptions createRayTracingCompositeColorPipelineOptions(const std::shared_ptr<LogicalDevice>& logicalDevice,
                                                                               const vk::DescriptorSetLayout rayTracingImagesDescriptorSetLayout)
  {
    GraphicsPipelineOptions options = createRayTracingCompositePipelineOptions(logicalDevice, rayTracingImagesDescriptorSetLayout);
    options.shaders.fragmentShader = "assets/shaders/RayTracingCompositeColor.frag.spv";
    options.states.depthStencilState = gps::depthStencilStateNone;

    return options;
  }

  // Fills the scene pass with the sky, without touching depth.
  inline GraphicsPipelineOptions createSkyPipelineOptions(const std::shared_ptr<LogicalDevice>& logicalDevice,
                                                          const vk::DescriptorSetLayout sceneDescriptorSetLayout)
  {
    return {
      .shaders {
        .vertexShader = "assets/shaders/Sky.vert.spv",
        .fragmentShader = "assets/shaders/Sky.frag.spv"
      },
      .states {
        .colorBlendState = gps::colorBlendState,
        .depthStencilState = gps::depthStencilStateNone,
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
          .size = sizeof(glm::mat4) * 2
        }
      },
      .descriptorSetLayouts {
        sceneDescriptorSetLayout
      }
    };
  }

  // The outline composite is drawn into the scene pass.
  inline GraphicsPipelineOptions createOutlinePipelineOptions(const std::shared_ptr<LogicalDevice>& logicalDevice,
                                                              const vk::DescriptorSetLayout maskDescriptorSetLayout,
                                                              const vk::DescriptorSetLayout colorsDescriptorSetLayout)
  {
    return {
      .shaders {
        .vertexShader = "assets/shaders/Outline.vert.spv",
        .fragmentShader = "assets/shaders/Outline.frag.spv"
      },
      .states {
        .colorBlendState = gps::colorBlendStateOverlay,
        .depthStencilState = gps::depthStencilStateNone,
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
          .size = sizeof(int32_t)
        }
      },
      .descriptorSetLayouts {
        maskDescriptorSetLayout,
        colorsDescriptorSetLayout
      }
    };
  }

} // vke::PipelineConfig

#endif //VULKANPROJECT_PIPELINECONFIG_H