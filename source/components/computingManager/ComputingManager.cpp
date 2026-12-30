#include "ComputingManager.h"
#include "components/assets/particleSystems/ParticleSystem.h"
#include "components/assets/particleSystems/SmokeSystem.h"
#include "components/commandBuffer/CommandBuffer.h"
#include "components/logicalDevice/LogicalDevice.h"
#include "components/physicalDevice/PhysicalDevice.h"
#include "components/pipelines/pipelineManager/PipelineManager.h"
#include "components/profiler/Profiler.h"
#include "components/renderingManager/FrameScheduler.h"
#include "components/renderingManager/renderer2D/Renderer2D.h"
#include "components/renderingManager/renderer3D/Renderer3D.h"

namespace vke {

  ComputingManager::ComputingManager(std::shared_ptr<LogicalDevice> logicalDevice,
                                     std::shared_ptr<FrameScheduler> frameScheduler,
                                     std::shared_ptr<Profiler> profiler)
    : m_logicalDevice(std::move(logicalDevice)), m_frameScheduler(std::move(frameScheduler)),
      m_profiler(std::move(profiler))
  {
    createCommandPool();

    m_computeCommandBuffer = std::make_shared<CommandBuffer>(m_logicalDevice, m_commandPool, "Compute");
    m_computeCommandBuffer->setProfiler(m_profiler.get());
  }

  void ComputingManager::doComputing(const std::shared_ptr<PipelineManager>& pipelineManager,
                                     const uint32_t currentFrame,
                                     const std::shared_ptr<Renderer2D>& renderer2D,
                                     const std::shared_ptr<Renderer3D>& renderer3D) const
  {
    // The dots' clock advances every frame, whether or not they run.
    pipelineManager->updateDotsPipeline(currentFrame);
    renderer3D->latchParticleSorting();

    const bool doDots = renderer2D->shouldDoDots();
    const auto& smokeSystems = renderer3D->getSmokeSystems();
    const auto& particleSystems = renderer3D->getParticleSystems();

    // Nothing to dispatch: no submission at all, and the frame's later submissions do not wait for compute.
    if (!doDots && smokeSystems.empty() && particleSystems.empty())
    {
      return;
    }

    // The simulations read these parameters, so they are written before compute is recorded and submitted.
    for (const auto& system : smokeSystems)
    {
      system->update(currentFrame);
    }

    for (const ParticleSystemSubmission& submission : particleSystems)
    {
      submission.system->prepareSimulation(currentFrame, submission.modelMatrix,
                                           renderer3D->sortsParticlesThisFrame());
    }

    // FrameScheduler::beginFrame() has already waited for the previous use of this
    // frame-in-flight slot, so the command buffer is safe to reset.
    m_computeCommandBuffer->setCurrentFrame(currentFrame);
    m_computeCommandBuffer->resetCommandBuffer();
    recordComputeCommandBuffer(pipelineManager, currentFrame, doDots, smokeSystems, particleSystems);

    m_frameScheduler->submitComputeCommandBuffer(m_computeCommandBuffer->getCommandBuffer());
  }

  void ComputingManager::recordComputeCommandBuffer(const std::shared_ptr<PipelineManager>& pipelineManager,
                                                    const uint32_t currentFrame,
                                                    const bool doDots,
                                                    const std::vector<std::shared_ptr<SmokeSystem>>& smokeSystems,
                                                    const std::vector<ParticleSystemSubmission>& particleSystems) const
  {
    // One pointer to this frame's inputs keeps the callback within std::function's small buffer.
    const struct {
      const PipelineManager* pipelineManager;
      uint32_t currentFrame;
      bool doDots;
      const std::vector<std::shared_ptr<SmokeSystem>>* smokeSystems;
      const std::vector<ParticleSystemSubmission>* particleSystems;
    } inputs { pipelineManager.get(), currentFrame, doDots, &smokeSystems, &particleSystems };
    const auto* in = &inputs;

    m_computeCommandBuffer->record([this, in] {
      const GpuProfileScope computeScope(*m_computeCommandBuffer, "Compute");

      if (in->doDots)
      {
        in->pipelineManager->computeDotsPipeline(m_computeCommandBuffer, in->currentFrame);
      }

      in->pipelineManager->computeSmokePipeline(m_computeCommandBuffer, in->currentFrame, in->smokeSystems);

      in->pipelineManager->computeParticlePipeline(m_computeCommandBuffer, in->currentFrame, in->particleSystems);
    });
  }

  void ComputingManager::createCommandPool()
  {
    const vk::CommandPoolCreateInfo poolInfo {
      .flags = vk::CommandPoolCreateFlagBits::eResetCommandBuffer ,
      .queueFamilyIndex = m_logicalDevice->getPhysicalDevice()->getQueueFamilies().computeFamily.value()
    };

    m_commandPool = m_logicalDevice->createCommandPool(poolInfo);
  }
} // namespace vke
