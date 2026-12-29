#ifndef VKE_PIPELINECONFIGVELOCITY_H
#define VKE_PIPELINECONFIGVELOCITY_H

#include "components/pipelines/implementations/common/GraphicsPipelineStates.h"
#include "components/pipelines/GraphicsPipeline.h"
#include "components/renderingManager/RenderTargetFormats.h"
#include "components/renderingManager/Velocity.h"
#include "components/renderingManager/renderer3D/PushConstantStages.h"
#include "components/renderingManager/renderer3D/Renderer3DPushConstants.h"
#include <vulkan/vulkan_raii.hpp>

// The velocity prepass pipelines: single sample, a two channel velocity image and the device's depth format, depth less
// with writes and no blending. They cull as the main pipelines they stand for do: velocityObjectCullBack for the ones
// that cull back faces (object, the dots, the cube map), the others for the ones that draw both sides (the textured
// plane, the magnify whirl mosaic, curtains, volume surfaces); the front face is counter clockwise in both. The object
// variants take the scene set at 0, the material set at 1 (read by the textured plane alone, so the others never bind
// it) and the velocity set at 2 (previous models and the two view-projections,
// Renderer3D::getVelocityDescriptorSetLayout).
namespace vke::PipelineConfig {

  inline GraphicsPipelineOptions createVelocityObjectPipelineOptions(const vk::DescriptorSetLayout sceneDescriptorSetLayout,
                                                                     const vk::DescriptorSetLayout materialDescriptorSetLayout,
                                                                     const vk::DescriptorSetLayout velocityDescriptorSetLayout)
  {
    return {
      .shaders {
        .vertexShader = "assets/shaders/renderObject/VelocityObject.vert.spv",
        .fragmentShader = "assets/shaders/renderObject/Velocity.frag.spv"
      },
      .states {
        .colorBlendState = gps::colorBlendState,
        .depthStencilState = gps::depthStencilState,
        .dynamicState = gps::dynamicState,
        .inputAssemblyState = gps::inputAssemblyStateTriangleList,
        .multisampleState = gps::multisampleStateNone,
        .rasterizationState = gps::rasterizationStateNoCull,
        .vertexInputState = gps::vertexInputStateVertexPositionAndTexCoord,
        .viewportState = gps::viewportState
      },
      .descriptorSetLayouts {
        sceneDescriptorSetLayout,
        materialDescriptorSetLayout,
        velocityDescriptorSetLayout
      },
      .colorFormat = velocityFormat
    };
  }

  // The same shaders, culling back faces
  inline GraphicsPipelineOptions createVelocityObjectCullBackPipelineOptions(const vk::DescriptorSetLayout sceneDescriptorSetLayout,
                                                                             const vk::DescriptorSetLayout materialDescriptorSetLayout,
                                                                             const vk::DescriptorSetLayout velocityDescriptorSetLayout)
  {
    auto options = createVelocityObjectPipelineOptions(sceneDescriptorSetLayout, materialDescriptorSetLayout,
                                                       velocityDescriptorSetLayout);

    options.states.rasterizationState = gps::rasterizationStateCullBack;

    return options;
  }

  // Discards the clear texels of the material at set 1, by the object's cutoff
  inline void useVelocityAlphaCutout(GraphicsPipelineOptions& options)
  {
    options.shaders.vertexShader = "assets/shaders/renderObject/VelocityAlphaCutout.vert.spv";
    options.shaders.fragmentShader = "assets/shaders/renderObject/VelocityAlphaCutout.frag.spv";
  }

  // `object`'s with an alpha cutoff, discarding as its main pass variant does
  inline GraphicsPipelineOptions createVelocityObjectAlphaCutoutPipelineOptions(const vk::DescriptorSetLayout sceneDescriptorSetLayout,
                                                                                const vk::DescriptorSetLayout materialDescriptorSetLayout,
                                                                                const vk::DescriptorSetLayout velocityDescriptorSetLayout)
  {
    auto options = createVelocityObjectCullBackPipelineOptions(sceneDescriptorSetLayout, materialDescriptorSetLayout,
                                                               velocityDescriptorSetLayout);

    useVelocityAlphaCutout(options);

    return options;
  }

  // Cut out by the texture's alpha as TexturedPlane.frag does, and drawn from both sides as the plane is
  inline GraphicsPipelineOptions createVelocityTexturedPlanePipelineOptions(const vk::DescriptorSetLayout sceneDescriptorSetLayout,
                                                                            const vk::DescriptorSetLayout materialDescriptorSetLayout,
                                                                            const vk::DescriptorSetLayout velocityDescriptorSetLayout)
  {
    auto options = createVelocityObjectPipelineOptions(sceneDescriptorSetLayout, materialDescriptorSetLayout,
                                                       velocityDescriptorSetLayout);

    useVelocityAlphaCutout(options);

    return options;
  }

  // Curtain.vert's displacement with the push constants the curtain pipelines push (the bumpy curtain's five floats are
  // the largest block, of which the shader reads the first three). The only velocity variant with a push range.
  inline GraphicsPipelineOptions createVelocityCurtainPipelineOptions(const vk::DescriptorSetLayout sceneDescriptorSetLayout,
                                                                      const vk::DescriptorSetLayout materialDescriptorSetLayout,
                                                                      const vk::DescriptorSetLayout velocityDescriptorSetLayout)
  {
    auto options = createVelocityObjectPipelineOptions(sceneDescriptorSetLayout, materialDescriptorSetLayout,
                                                       velocityDescriptorSetLayout);

    options.shaders.vertexShader = "assets/shaders/renderObject/VelocityCurtain.vert.spv";
    options.states.vertexInputState = gps::vertexInputStateVertexPositionOnly;
    options.pushConstantRanges = {
      {
        .stageFlags = pushConstantStages(PipelineType::bumpyCurtain),
        .offset = 0,
        .size = sizeof(BumpyCurtainPushConstant)
      }
    };

    return options;
  }

  inline GraphicsPipelineOptions createVelocityVolumeSurfacePipelineOptions(const vk::DescriptorSetLayout sceneDescriptorSetLayout,
                                                                            const vk::DescriptorSetLayout materialDescriptorSetLayout,
                                                                            const vk::DescriptorSetLayout velocityDescriptorSetLayout)
  {
    auto options = createVelocityObjectPipelineOptions(sceneDescriptorSetLayout, materialDescriptorSetLayout,
                                                       velocityDescriptorSetLayout);

    options.shaders.vertexShader = "assets/shaders/volumeSurface/VolumeSurfaceVelocity.vert.spv";
    options.states.vertexInputState = gps::vertexInputStateVolumeVertexPositionOnly;

    return options;
  }

  // The velocity debug view: a fullscreen pass writing the display image from the velocity (binding 0) and depth
  // (binding 1) of one set
  inline GraphicsPipelineOptions createVelocityDebugPipelineOptions(const vk::DescriptorSetLayout velocityImagesDescriptorSetLayout)
  {
    return {
      .shaders {
        .vertexShader = "assets/shaders/Outline.vert.spv",
        .fragmentShader = "assets/shaders/post/VelocityDebug.frag.spv"
      },
      .states {
        .colorBlendState = gps::colorBlendState,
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
          .size = sizeof(VelocityDebugPush)
        }
      },
      .descriptorSetLayouts {
        velocityImagesDescriptorSetLayout
      },
      .colorFormat = displayColorFormat,
      .hasDepthAttachment = false
    };
  }

} // namespace vke::PipelineConfig

#endif //VKE_PIPELINECONFIGVELOCITY_H
