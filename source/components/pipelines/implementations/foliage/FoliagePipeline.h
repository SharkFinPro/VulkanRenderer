#ifndef VKE_FOLIAGEPIPELINE_H
#define VKE_FOLIAGEPIPELINE_H

#include "FoliageGeneratorPipeline.h"
#include "components/pipelines/GraphicsPipeline.h"
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace vke {

  class DescriptorSet;
  class Texture2D;
  class UniformBuffer;

  struct FoliagePipelineOptions {
    // Generates the kind's geometry from gl_VertexIndex and gl_InstanceIndex as a triangle strip, with no vertex input
    std::string vertexShader;
    // Writes the kind's traced triangles (FoliageGeneratorPipeline); built only where ray tracing is supported
    std::string generatorShader;
    // Sampled by Foliage.frag and the foliage hit shaders, cut out by its alpha
    std::string texturePath;
    // The vertex shader's push-constant block
    uint32_t pushConstantSize = 0;
    // The generator's push-constant block
    uint32_t generatorPushConstantSize = 0;
    // The velocity prepass's variant of vertexShader, posing the kind at the current and the previous time
    std::string velocityVertexShader;
    // Its push-constant block
    uint32_t velocityPushConstantSize = 0;
  };

  // What every foliage kind's pipelines share: a raster pipeline drawing its strips with Foliage.frag (set 0: the view
  // projection at binding 0 and the leaf texture at binding 1; set 1: the lighting set), the leaf texture, and the
  // generator that writes its traced triangles, and the velocity prepass's pipeline: the kind's velocity vertex shader
  // with VelocityFoliage.frag (set 0 as the raster pipeline's, set 1 unused, set 2 the velocity set), single sample,
  // cut out at the same alpha the raster pass draws from. A kind derives from it and adds its submissions' draws and
  // dispatches (docs/architecture/foliage.md).
  class FoliagePipeline : public GraphicsPipeline {
  public:
    [[nodiscard]] const std::shared_ptr<Texture2D>& getTexture() const;

    // Points the frame's set at the texture's image if that is another one now. Once per frame, before anything binds the
    // set and before the views are recorded.
    void refreshTextureDescriptor(uint32_t currentFrame);

    // Records the view's view projection, which the vertex shader reads, into the frame's buffer; once per view, with
    // the barriers Renderer3D::recordViewUniforms issues around it, and before the frame's first draw.
    void recordViewUniforms(const RenderInfo& renderInfo) const;

    // Makes the raster pipeline again for the scene's sample count, retiring the old one
    void recreateScenePipelines(const std::shared_ptr<LogicalDevice>& logicalDevice);

  protected:
    FoliagePipeline(const std::shared_ptr<LogicalDevice>& logicalDevice,
                    const vk::raii::CommandPool& commandPool,
                    vk::DescriptorPool descriptorPool,
                    const std::shared_ptr<DescriptorSet>& lightingDescriptorSet,
                    vk::DescriptorSetLayout velocityDescriptorSetLayout,
                    const FoliagePipelineOptions& options);

    // Binds the pipeline and its sets for the scene pass; call before the kind's draws
    void beginRendering(const RenderInfo* renderInfo) const;

    // Binds the velocity pipeline, set 0 and the velocity set (set 2); call before the kind's velocity draws
    void beginVelocityRendering(const RenderInfo* renderInfo,
                                vk::DescriptorSet velocityDescriptorSet) const;

    // The pipeline beginVelocityRendering binds, for the kind's push constants
    [[nodiscard]] const GraphicsPipeline& getVelocityPipeline() const;

    // Only where ray tracing is supported
    [[nodiscard]] const FoliageGeneratorPipeline& getGenerator() const;

  private:
    FoliagePipelineOptions m_options;

    std::shared_ptr<UniformBuffer> m_transformUniform;

    std::shared_ptr<DescriptorSet> m_foliageDescriptorSet;
    std::shared_ptr<DescriptorSet> m_lightingDescriptorSet;

    std::shared_ptr<Texture2D> m_texture;

    // Per frame slot: the texture's getImageVersion when the slot's set was written
    std::vector<uint32_t> m_writtenTextureVersions;

    std::unique_ptr<GraphicsPipeline> m_velocityPipeline;

    std::unique_ptr<FoliageGeneratorPipeline> m_generator;

    void createDescriptorSet(const std::shared_ptr<LogicalDevice>& logicalDevice,
                             vk::DescriptorPool descriptorPool);
  };

} // namespace vke

#endif //VKE_FOLIAGEPIPELINE_H
