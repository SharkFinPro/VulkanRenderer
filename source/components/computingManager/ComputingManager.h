#ifndef VKE_COMPUTINGMANAGER_H
#define VKE_COMPUTINGMANAGER_H

#include <vulkan/vulkan_raii.hpp>
#include <memory>
#include <vector>

namespace vke {

  class CommandBuffer;
  class FrameScheduler;
  class LogicalDevice;
  class PipelineManager;
  class Profiler;
  class Renderer2D;
  class Renderer3D;
  class SmokeSystem;
  struct ParticleSystemSubmission;

  class ComputingManager {
  public:
    ComputingManager(std::shared_ptr<LogicalDevice> logicalDevice,
                     std::shared_ptr<FrameScheduler> frameScheduler,
                     std::shared_ptr<Profiler> profiler);

    void doComputing(const std::shared_ptr<PipelineManager>& pipelineManager,
                     uint32_t currentFrame,
                     const std::shared_ptr<Renderer2D>& renderer2D,
                     const std::shared_ptr<Renderer3D>& renderer3D) const;

  private:
    std::shared_ptr<LogicalDevice> m_logicalDevice;

    std::shared_ptr<FrameScheduler> m_frameScheduler;

    std::shared_ptr<Profiler> m_profiler;

    vk::raii::CommandPool m_commandPool = nullptr;

    std::shared_ptr<CommandBuffer> m_computeCommandBuffer;

    void recordComputeCommandBuffer(const std::shared_ptr<PipelineManager>& pipelineManager,
                                    uint32_t currentFrame,
                                    bool doDots,
                                    const std::vector<std::shared_ptr<SmokeSystem>>& smokeSystems,
                                    const std::vector<ParticleSystemSubmission>& particleSystems) const;

    void createCommandPool();
  };

} // namespace vke

#endif //VKE_COMPUTINGMANAGER_H
