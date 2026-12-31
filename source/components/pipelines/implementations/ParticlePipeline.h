#ifndef VKE_PARTICLEPIPELINE_H
#define VKE_PARTICLEPIPELINE_H

#include "components/pipelines/ComputePipeline.h"
#include "components/assets/particleSystems/ParticleSort.h"
#include "components/pipelines/GraphicsPipeline.h"
#include "components/renderingManager/ViewMask.h"
#include "ParticleSortPipeline.h"
#include <vulkan/vulkan_raii.hpp>
#include <array>
#include <memory>
#include <vector>

namespace vke {

  class DescriptorSet;
  class ParticleSystem;
  struct ParticleSystemSubmission;
  class UniformBuffer;

  // Simulates and draws ParticleSystems. The compute pipeline is this object: an update pass over every system, then a
  // spawn pass over the systems that spawn (a push constant picks the pass). The draw is one of two graphics
  // pipelines, alpha blended or additive, each drawing a system's live particles as quads facing the camera, stretched
  // along their motion or flat per the description's facing (an indirect draw of 6 vertices per live particle), depth
  // tested and not written. Set 0 of every pipeline is the system's set,
  // set 1 the camera. A view draws the alpha blended systems farthest first, then the additive ones in submission order,
  // and sorts the particles of each alpha blended system it draws for its camera first (recordSort).
  class ParticlePipeline final : public ComputePipeline {
  public:
    ParticlePipeline(const std::shared_ptr<LogicalDevice>& logicalDevice,
                     vk::DescriptorPool descriptorPool,
                     vk::DescriptorSetLayout particleSystemDescriptorSetLayout,
                     vk::DescriptorSetLayout fogDescriptorSetLayout);

    // Records the view's camera, which the vertex shader reads, into the frame's buffer; once per view, with the
    // barriers Renderer3D::recordViewUniforms issues around it.
    void recordViewUniforms(const RenderInfo& renderInfo) const;

    // Sorts, for the view, the particles of every alpha blended system the view draws (render's test), farthest first,
    // into each system's sort list; once per view, after recordViewUniforms and outside render passes. A view's sorts
    // are recorded before its passes, and the next view's after them, so the lists are reused view to view.
    void recordSort(const RenderInfo& renderInfo,
                    const std::vector<ParticleSystemSubmission>& submissions) const;

    // Makes the draw pipelines again for the scene's sample count, retiring the old ones
    void recreateScenePipelines(const std::shared_ptr<LogicalDevice>& logicalDevice);

    // Two dispatches per spawning system, one per other system. Every system's ParticleSystem::prepareSimulation has
    // run for the frame.
    void compute(const std::shared_ptr<CommandBuffer>& commandBuffer,
                 uint32_t currentFrame,
                 const std::vector<ParticleSystemSubmission>* submissions) const;

    void render(const RenderInfo* renderInfo,
                const std::vector<ParticleSystemSubmission>* submissions) const;

  private:
    std::shared_ptr<UniformBuffer> m_cameraUniform;
    std::shared_ptr<DescriptorSet> m_cameraDescriptorSet;

    std::unique_ptr<ParticleSortPipeline> m_sortPipeline;

    std::unique_ptr<GraphicsPipeline> m_alphaPipeline;
    std::unique_ptr<GraphicsPipeline> m_additivePipeline;
    std::unique_ptr<GraphicsPipeline> m_foggedAlphaPipeline;
    std::unique_ptr<GraphicsPipeline> m_foggedAdditivePipeline;

    // Scratch of render, kept to avoid an allocation a frame: the systems drawn and how they order
    struct DrawScratch {
      std::vector<const ParticleSystemSubmission*> drawn;
      std::vector<ParticleDrawItem> items;
      std::vector<uint32_t> order;
    };

    // By view slot, since views are recorded on different threads
    mutable std::array<DrawScratch, ViewMask::s_maxViews> m_drawScratch;

    void recordUpdatePass(const CommandBuffer& commandBuffer,
                          uint32_t currentFrame,
                          const std::vector<ParticleSystemSubmission>& submissions) const;

    void recordSpawnPass(const CommandBuffer& commandBuffer,
                         uint32_t currentFrame,
                         const std::vector<ParticleSystemSubmission>& submissions) const;

    // Copies every system's live count into its count readback, and the particles of each that asked for a readback
    // into its readback buffer
    void recordReadbacks(const CommandBuffer& commandBuffer,
                         uint32_t currentFrame,
                         const std::vector<ParticleSystemSubmission>& submissions) const;

    // A draw pipeline with the sets every system of the view shares
    void bindDrawPipeline(const GraphicsPipeline& pipeline,
                          const RenderInfo& renderInfo) const;

    void bindSystem(const CommandBuffer& commandBuffer,
                    const ParticleSystem& system,
                    uint32_t currentFrame) const;

    void createCameraDescriptorSet(const std::shared_ptr<LogicalDevice>& logicalDevice,
                                   vk::DescriptorPool descriptorPool);

    vk::DescriptorSetLayout m_particleSystemDescriptorSetLayout;
    vk::DescriptorSetLayout m_fogDescriptorSetLayout;

    // The four draw pipelines, each blend with and without fog
    void createGraphicsPipelines(const std::shared_ptr<LogicalDevice>& logicalDevice,
                                 vk::DescriptorSetLayout particleSystemDescriptorSetLayout,
                                 vk::DescriptorSetLayout fogDescriptorSetLayout);

    // With fogDescriptorSetLayout, a variant for a view with fog, that view's fog set at set 2
    [[nodiscard]] std::unique_ptr<GraphicsPipeline> createGraphicsPipeline(
      const std::shared_ptr<LogicalDevice>& logicalDevice,
      vk::DescriptorSetLayout particleSystemDescriptorSetLayout,
      const vk::PipelineColorBlendStateCreateInfo& colorBlendState,
      const char* fragmentShader,
      vk::DescriptorSetLayout fogDescriptorSetLayout = {}) const;

    [[nodiscard]] const GraphicsPipeline& drawPipeline(bool additive,
                                                       bool fogged) const;
  };

} // namespace vke

#endif //VKE_PARTICLEPIPELINE_H
