#ifndef VKE_FOLIAGEPIPELINE_H
#define VKE_FOLIAGEPIPELINE_H

#include "FoliageGeneratorPipeline.h"
#include "components/pipelines/GraphicsPipeline.h"
#include <cstdint>
#include <memory>
#include <string>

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
  };

  // What every foliage kind's pipelines share: a raster pipeline drawing its strips with Foliage.frag (set 0: the view
  // projection at binding 0 and the leaf texture at binding 1; set 1: the lighting set), the leaf texture, and the
  // generator that writes its traced triangles. A kind derives from it and adds its submissions' draws and dispatches
  // (docs/architecture/foliage.md).
  class FoliagePipeline : public GraphicsPipeline {
  public:
    [[nodiscard]] const std::shared_ptr<Texture2D>& getTexture() const;

    // Records the view's view projection, which the vertex shader reads, into the frame's buffer; once per view, with
    // the barriers Renderer3D::recordViewUniforms issues around it.
    void recordViewUniforms(const RenderInfo& renderInfo) const;

  protected:
    FoliagePipeline(const std::shared_ptr<LogicalDevice>& logicalDevice,
                    const vk::raii::CommandPool& commandPool,
                    vk::DescriptorPool descriptorPool,
                    const std::shared_ptr<DescriptorSet>& lightingDescriptorSet,
                    const FoliagePipelineOptions& options);

    // Binds the pipeline and its sets for the scene pass; call before the kind's draws
    void beginRendering(const RenderInfo* renderInfo) const;

    // Only where ray tracing is supported
    [[nodiscard]] const FoliageGeneratorPipeline& getGenerator() const;

  private:
    std::shared_ptr<UniformBuffer> m_transformUniform;

    std::shared_ptr<DescriptorSet> m_foliageDescriptorSet;
    std::shared_ptr<DescriptorSet> m_lightingDescriptorSet;

    std::shared_ptr<Texture2D> m_texture;

    std::unique_ptr<FoliageGeneratorPipeline> m_generator;

    void createDescriptorSet(const std::shared_ptr<LogicalDevice>& logicalDevice,
                             vk::DescriptorPool descriptorPool);
  };

} // namespace vke

#endif //VKE_FOLIAGEPIPELINE_H
