#ifndef VKE_PARTICLESORTPIPELINE_H
#define VKE_PARTICLESORTPIPELINE_H

#include "components/pipelines/ComputePipeline.h"
#include "components/renderingManager/ViewMask.h"
#include <glm/vec4.hpp>
#include <vulkan/vulkan_raii.hpp>
#include <memory>

namespace vke {

  class CommandBuffer;
  class LogicalDevice;
  class ParticleSystem;

  // Sorts the live particles of a particle system for one view, farthest first, into the system's sort list (binding 6
  // of its set): a bitonic sort over keys of the particles' view-space depth, planned by particleSortPasses. The layout
  // is the system's set and a push constant block.
  class ParticleSortPipeline final : public ComputePipeline {
  public:
    ParticleSortPipeline(const std::shared_ptr<LogicalDevice>& logicalDevice,
                         vk::DescriptorSetLayout particleSystemDescriptorSetLayout);

    // Binds the pipeline; before the first record of a view
    void bind(const CommandBuffer& commandBuffer) const;

    // Records the sort of the system's frame buffer for the view whose view matrix has this third row: the keys, then
    // every pass, each behind a barrier on the one before, then the copy of a sort readback the view claims (view is
    // its mask). The system's step must have finished (the compute queue's semaphore) and the caller issues the
    // barriers around the whole sort.
    void record(const CommandBuffer& commandBuffer,
                ParticleSystem& system,
                uint32_t currentFrame,
                const glm::vec4& depthRow,
                ViewMask view) const;
  };

} // namespace vke

#endif //VKE_PARTICLESORTPIPELINE_H
