#ifndef VKE_PARTICLEPIPELINE_H
#define VKE_PARTICLEPIPELINE_H

#include "components/pipelines/ComputePipeline.h"
#include "components/pipelines/GraphicsPipeline.h"
#include <vulkan/vulkan_raii.hpp>
#include <memory>
#include <vector>

namespace vke {

  class DescriptorSet;
  struct ParticleSystemSubmission;
  class UniformBuffer;

  // Simulates and draws ParticleSystems. The compute pipeline is this object; the draw is one of two graphics
  // pipelines, alpha blended or additive, each drawing a system's particles as camera-facing quads (6 vertices per
  // instance), depth tested and not written. Set 0 of every pipeline is the system's set, set 1 the camera.
  class ParticlePipeline final : public ComputePipeline {
  public:
    ParticlePipeline(const std::shared_ptr<LogicalDevice>& logicalDevice,
                     vk::DescriptorPool descriptorPool,
                     vk::DescriptorSetLayout particleSystemDescriptorSetLayout);

    // Records the view's camera, which the vertex shader reads, into the frame's buffer; once per view, with the
    // barriers Renderer3D::recordViewUniforms issues around it.
    void recordViewUniforms(const RenderInfo& renderInfo) const;

    // One dispatch per system. Every system's ParticleSystem::prepareSimulation has run for the frame.
    void compute(const std::shared_ptr<CommandBuffer>& commandBuffer,
                 uint32_t currentFrame,
                 const std::vector<ParticleSystemSubmission>* submissions) const;

    void render(const RenderInfo* renderInfo,
                const std::vector<ParticleSystemSubmission>* submissions) const;

  private:
    std::shared_ptr<UniformBuffer> m_cameraUniform;
    std::shared_ptr<DescriptorSet> m_cameraDescriptorSet;

    std::unique_ptr<GraphicsPipeline> m_alphaPipeline;
    std::unique_ptr<GraphicsPipeline> m_additivePipeline;

    void createCameraDescriptorSet(const std::shared_ptr<LogicalDevice>& logicalDevice,
                                   vk::DescriptorPool descriptorPool);

    [[nodiscard]] std::unique_ptr<GraphicsPipeline> createGraphicsPipeline(
      const std::shared_ptr<LogicalDevice>& logicalDevice,
      vk::DescriptorSetLayout particleSystemDescriptorSetLayout,
      const vk::PipelineColorBlendStateCreateInfo& colorBlendState) const;
  };

} // namespace vke

#endif //VKE_PARTICLEPIPELINE_H
