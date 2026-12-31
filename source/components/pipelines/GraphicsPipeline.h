#ifndef VKE_GRAPHICSPIPELINE_H
#define VKE_GRAPHICSPIPELINE_H

#include "Pipeline.h"
#include "components/renderingManager/RenderTargetFormats.h"
#include "components/renderingManager/Temporal.h"
#include "components/renderingManager/ViewMask.h"
#include "components/renderingManager/renderer3D/RayQueryShading.h"
#include "shaderModules/ShaderModule.h"
#include <glm/gtc/type_ptr.hpp>
#include <glm/mat4x4.hpp>
#include <glm/vec2.hpp>
#include <glm/vec3.hpp>
#include <memory>
#include <string>
#include <vector>

// getProjectionMatrix() below is compiled into every translation unit that calls it, so one built without the engine's
// compile definitions would produce a different matrix under the same inline function.
static_assert(GLM_CONFIG_CLIP_CONTROL & GLM_CLIP_CONTROL_ZO_BIT,
              "GLM must use Vulkan's 0..1 depth range: define GLM_FORCE_DEPTH_ZERO_TO_ONE before any GLM include "
              "(linking the VulkanEngine target does this)");

namespace vke {

  class CommandBuffer;
  struct SkySettings;

  struct RenderInfo {
    std::shared_ptr<CommandBuffer> commandBuffer;
    uint32_t currentFrame;
    glm::vec3 viewPosition;
    // Stored by value (64 bytes): call sites bind temporaries here (e.g. glm::mat4(1.0), a
    // light's view-projection return value), and RenderInfo is itself copied, so a reference
    // member would dangle.
    glm::mat4 viewMatrix;
    vk::Extent2D extent;

    float fieldOfView = 45.0f;
    float nearPlane = 0.1f;
    float farPlane = 1000.0f;

    // The view being drawn: submissions whose mask does not include it are not drawn in it
    ViewMask viewMask;

    // The sky of the view being drawn, which the View owns; null where no view is (a shadow map)
    const SkySettings* sky = nullptr;

    // Whether the view records a velocity pass this frame, and then the view-projection of the frame before
    // (unjittered, as viewMatrix and getProjectionMatrix() are, so the velocity of a jittered projection stays that of
    // the camera)
    bool velocity = false;
    // Whether the view wants directional shadows (View::setDirectionalShadows): cascades in raster, rays in traced fog
    bool directionalShadows = true;
    // Whether the view draws the renderer's grid while that is on (View::setDrawsGrid)
    bool drawsGrid = true;
    // Whether the view records a G-buffer pass this frame (renderingManager/GBuffer.h); velocity holds then too
    bool gbuffer = false;
    // Whether the view lights that G-buffer in a deferred lighting pass, which draws its objects and volume surfaces
    bool deferred = false;
    // How the view is drawn while ray tracing
    RayTracedPath rayPath = RayTracedPath::pipeline;
    // What the ray query shader has to shade, when the path is one of its own
    RayQueryFeatures rayFeatures {};
    // Whether some submitted light does not light this view
    bool lightsLeftOut = false;
    // The view's fog set (FogTarget), from which the draws that blend take the fog; null without fog this frame
    vk::DescriptorSet fogSet;
    // The view's first word of light tile data, when it reads light tiles (lighting/lights/LightTiles.h)
    uint32_t lightTileBase = 0;
    // Rendered pixels per shown pixel, for sizes given in pixels (lines, outlines, points)
    float pixelScale = 1.0f;
    // Whether the view sorts its alpha blended particles this frame
    bool sortParticles = true;
    glm::mat4 previousViewProjection { 1.0f };

    // The sub-pixel offset of this view's projection this frame, in pixels (Temporal.h); zero unless the view records
    // temporal anti-aliasing
    glm::vec2 jitter { 0.0f };

    // Read through getProjectionMatrix(); the field is only filled on first use.
    mutable glm::mat4 projectionMatrix;
    mutable bool shouldCreateProjectionMatrix = true;

    [[nodiscard]] glm::mat4& getProjectionMatrix() const
    {
      if (shouldCreateProjectionMatrix)
      {
        projectionMatrix = glm::perspective(
          glm::radians(fieldOfView),
          static_cast<float>(extent.width) / static_cast<float>(extent.height),
          nearPlane,
          farPlane
        );

        projectionMatrix[1][1] *= -1;

        shouldCreateProjectionMatrix = false;
      }

      return projectionMatrix;
    }

    // The projection of everything rasterized or traced into this view's scene color: the projection itself unless the
    // view jitters. Culling, picking, the cascades' fit and the velocity matrices use getProjectionMatrix().
    [[nodiscard]] glm::mat4 getJitteredProjectionMatrix() const
    {
      return jitterProjection(getProjectionMatrix(), jitter, extent.width, extent.height);
    }
  };

  struct GraphicsPipelineOptions {
    struct {
      std::string vertexShader;
      std::string geometryShader;
      std::string tesselationControlShader;
      std::string tesselationEvaluationShader;
      std::string fragmentShader;

      [[nodiscard]] std::vector<ShaderModule> getShaderModules(const std::shared_ptr<LogicalDevice>& logicalDevice) const
      {
        std::vector<ShaderModule> shaderModules;

        if (!vertexShader.empty())
        {
          shaderModules.emplace_back(logicalDevice, vertexShader.c_str(), vk::ShaderStageFlagBits::eVertex);
        }

        if (!fragmentShader.empty())
        {
          shaderModules.emplace_back(logicalDevice, fragmentShader.c_str(), vk::ShaderStageFlagBits::eFragment);
        }

        if (!geometryShader.empty())
        {
          shaderModules.emplace_back(logicalDevice, geometryShader.c_str(), vk::ShaderStageFlagBits::eGeometry);
        }

        if (!tesselationControlShader.empty())
        {
          shaderModules.emplace_back(logicalDevice, tesselationControlShader.c_str(), vk::ShaderStageFlagBits::eTessellationControl);
        }

        if (!tesselationEvaluationShader.empty())
        {
          shaderModules.emplace_back(logicalDevice, tesselationEvaluationShader.c_str(), vk::ShaderStageFlagBits::eTessellationEvaluation);
        }

        return shaderModules;
      }

      static std::vector<vk::PipelineShaderStageCreateInfo> getShaderStages(const std::vector<ShaderModule>& shaderModules)
      {
        std::vector<vk::PipelineShaderStageCreateInfo> pipelineShaderStageCreateInfos;

        for (const auto& shaderModule : shaderModules)
        {
          pipelineShaderStageCreateInfos.push_back(shaderModule.getShaderStageCreateInfo());
        }

        return pipelineShaderStageCreateInfos;
      }
    } shaders;

    struct {
      vk::PipelineColorBlendStateCreateInfo colorBlendState{};
      vk::PipelineDepthStencilStateCreateInfo depthStencilState{};
      vk::PipelineDynamicStateCreateInfo dynamicState{};
      vk::PipelineInputAssemblyStateCreateInfo inputAssemblyState{};
      vk::PipelineMultisampleStateCreateInfo multisampleState{};
      vk::PipelineRasterizationStateCreateInfo rasterizationState{};
      vk::PipelineTessellationStateCreateInfo tessellationState{};
      vk::PipelineVertexInputStateCreateInfo vertexInputState{};
      vk::PipelineViewportStateCreateInfo viewportState{};
    } states;

    std::vector<vk::PushConstantRange> pushConstantRanges;

    std::vector<vk::DescriptorSetLayout> descriptorSetLayouts;

    vk::Format colorFormat = sceneColorFormat;

    // Color attachments after the first, for a pass that writes several; the blend state has one entry for each
    std::vector<vk::Format> additionalColorFormats;

    // eUndefined selects the device's default depth format (PhysicalDevice::findDepthFormat).
    // Pipelines rendering to other depth targets (e.g. shadow maps) must set this explicitly.
    vk::Format depthFormat = vk::Format::eUndefined;

    // False for pipelines drawn in a pass that has no depth attachment.
    bool hasDepthAttachment = true;

    // Specialization constant 0 of every stage (shaders/common/TwoSided.glsl), set for a two-sided variant
    bool twoSided = false;

    // Specialization constant 1, set for an alpha cutout variant (shaders/renderObject)
    bool alphaCutout = false;
  };

  class GraphicsPipeline : public Pipeline {
  public:
    GraphicsPipeline() = default;

    GraphicsPipeline(const std::shared_ptr<LogicalDevice>& logicalDevice,
                     const GraphicsPipelineOptions& graphicsPipelineOptions);

    // Replaces the pipeline with one of the options, retiring the old one. A throw leaves the old one.
    void recreate(const std::shared_ptr<LogicalDevice>& logicalDevice,
                  const GraphicsPipelineOptions& graphicsPipelineOptions);

    void bind(const std::shared_ptr<CommandBuffer>& commandBuffer) const;

    void bindDescriptorSet(const std::shared_ptr<CommandBuffer>& commandBuffer,
                           vk::DescriptorSet descriptorSet,
                           uint32_t location) const;

  protected:
    void createPipelineLayout(const std::shared_ptr<LogicalDevice>& logicalDevice,
                              const GraphicsPipelineOptions& graphicsPipelineOptions);

    void createPipeline(const std::shared_ptr<LogicalDevice>& logicalDevice,
                        const GraphicsPipelineOptions& graphicsPipelineOptions);

  private:
    // For the triangle count of the draws recorded while this is bound
    vk::PrimitiveTopology m_topology = vk::PrimitiveTopology::eTriangleList;
  };

} // namespace vke

#endif //VKE_GRAPHICSPIPELINE_H