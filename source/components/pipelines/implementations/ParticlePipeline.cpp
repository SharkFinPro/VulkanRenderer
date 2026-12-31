#include "ParticlePipeline.h"
#include "ParticleSortPipeline.h"
#include "common/GraphicsPipelineStates.h"
#include "components/assets/particleSystems/ParticleParams.h"
#include "components/assets/particleSystems/ParticleSystem.h"
#include "components/commandBuffer/CommandBuffer.h"
#include "components/logicalDevice/LogicalDevice.h"
#include "components/pipelines/descriptorSets/DescriptorSet.h"
#include "components/pipelines/uniformBuffers/UniformBuffer.h"
#include "components/profiler/Profiler.h"
#include "utilities/Frustum.h"
#include <glm/geometric.hpp>
#include <glm/mat4x4.hpp>
#include <glm/vec3.hpp>
#include <glm/vec4.hpp>
#include <algorithm>
#include <cstddef>
#include <optional>

namespace {

  struct CameraUniform {
    glm::mat4 view;
    glm::mat4 proj;
    uint32_t sorted;
  };

  const std::vector<vk::DescriptorSetLayoutBinding> cameraLayoutBindings {
    {
      .binding = 0,
      .descriptorType = vk::DescriptorType::eUniformBuffer,
      .descriptorCount = 1,
      .stageFlags = vk::ShaderStageFlagBits::eVertex
    }
  };

}

namespace vke {

  namespace {
    // Makes the writes so far of the source stage visible to the given stage
    void writeBarrier(const CommandBuffer& commandBuffer,
                      const vk::PipelineStageFlags2 srcStage,
                      const vk::AccessFlags2 srcAccess,
                      const vk::PipelineStageFlags2 dstStage,
                      const vk::AccessFlags2 dstAccess)
    {
      const vk::MemoryBarrier2 barrier {
        .srcStageMask = srcStage,
        .srcAccessMask = srcAccess,
        .dstStageMask = dstStage,
        .dstAccessMask = dstAccess
      };

      commandBuffer.pipelineBarrier({ .memoryBarrierCount = 1, .pMemoryBarriers = &barrier });
    }

    // Whether the view draws the submission: simulated this frame, in the view's mask, and not outside its frustum
    bool isDrawnIn(const ParticleSystemSubmission& submission,
                   const RenderInfo& renderInfo,
                   const Frustum& frustum)
    {
      const ParticleSystem& system = *submission.system;

      // Submitted after compute was recorded: its buffer for this frame holds no particles of this frame
      if (!system.isSimulatedThisFrame() || !submission.viewMask.includes(renderInfo.viewMask))
      {
        return false;
      }

      // A system whose bounds are unknown is drawn in every view
      const std::optional<AABB> bounds = system.getWorldBounds();

      return !bounds || frustum.intersects(*bounds);
    }

    // The center of the system's bounds, or where its emitter is
    glm::vec3 systemCenter(const ParticleSystemSubmission& submission)
    {
      const std::optional<AABB> bounds = submission.system->getWorldBounds();

      return bounds ? 0.5f * (bounds->min + bounds->max) : glm::vec3(submission.modelMatrix[3]);
    }

    // Makes the compute shader's storage writes so far visible to the given stage
    void storageWriteBarrier(const CommandBuffer& commandBuffer,
                             const vk::PipelineStageFlags2 dstStage,
                             const vk::AccessFlags2 dstAccess)
    {
      writeBarrier(commandBuffer, vk::PipelineStageFlagBits2::eComputeShader,
                   vk::AccessFlagBits2::eShaderStorageWrite, dstStage, dstAccess);
    }
  }

  ParticlePipeline::ParticlePipeline(const std::shared_ptr<LogicalDevice>& logicalDevice,
                                     const vk::DescriptorPool descriptorPool,
                                     const vk::DescriptorSetLayout particleSystemDescriptorSetLayout,
                                     const vk::DescriptorSetLayout fogDescriptorSetLayout)
    : m_cameraUniform(std::make_shared<UniformBuffer>(logicalDevice, sizeof(CameraUniform)))
  {
    createCameraDescriptorSet(logicalDevice, descriptorPool);

    const ComputePipelineOptions computePipelineOptions {
      .shaders {
        .computeShader = "assets/shaders/particles/Particle.comp.spv"
      },
      .pushConstantRanges {
        {
          .stageFlags = vk::ShaderStageFlagBits::eCompute,
          .offset = 0,
          .size = sizeof(uint32_t)
        }
      },
      .descriptorSetLayouts {
        particleSystemDescriptorSetLayout
      }
    };

    ComputePipeline::createPipeline(logicalDevice, computePipelineOptions);

    setDebugName(*logicalDevice, "particlesCompute");

    m_sortPipeline = std::make_unique<ParticleSortPipeline>(logicalDevice, particleSystemDescriptorSetLayout);

    m_particleSystemDescriptorSetLayout = particleSystemDescriptorSetLayout;
    m_fogDescriptorSetLayout = fogDescriptorSetLayout;

    createGraphicsPipelines(logicalDevice, particleSystemDescriptorSetLayout, fogDescriptorSetLayout);
  }

  void ParticlePipeline::recreateScenePipelines(const std::shared_ptr<LogicalDevice>& logicalDevice)
  {
    createGraphicsPipelines(logicalDevice, m_particleSystemDescriptorSetLayout, m_fogDescriptorSetLayout);
  }

  void ParticlePipeline::createGraphicsPipelines(const std::shared_ptr<LogicalDevice>& logicalDevice,
                                                 const vk::DescriptorSetLayout particleSystemDescriptorSetLayout,
                                                 const vk::DescriptorSetLayout fogDescriptorSetLayout)
  {
    const auto build = [&](const vk::PipelineColorBlendStateCreateInfo& blend,
                           const char* fragmentShader,
                           const char* name,
                           const vk::DescriptorSetLayout fogLayout = {}) {
      auto pipeline = createGraphicsPipeline(logicalDevice, particleSystemDescriptorSetLayout, blend, fragmentShader,
                                             fogLayout);
      pipeline->setDebugName(*logicalDevice, name);

      return pipeline;
    };

    // All leave the target's alpha alone: the scene image is itself drawn alpha blended into the UI
    auto alpha = build(gps::colorBlendStateOverlay, "assets/shaders/particles/Particle.frag.spv", "particlesAlpha");
    auto additive = build(gps::colorBlendStateParticleAdditive, "assets/shaders/particles/Particle.frag.spv",
                          "particlesAdditive");
    auto foggedAlpha = build(gps::colorBlendStateOverlay, "assets/shaders/particles/ParticleFogged.frag.spv",
                             "particlesAlphaFogged", fogDescriptorSetLayout);
    auto foggedAdditive = build(gps::colorBlendStateParticleAdditive,
                                "assets/shaders/particles/ParticleFoggedAdditive.frag.spv", "particlesAdditiveFogged",
                                fogDescriptorSetLayout);

    // All four exist, so the old ones can go; a throw above leaves them as they were
    const auto replace = [&logicalDevice](std::unique_ptr<GraphicsPipeline>& pipeline,
                                          std::unique_ptr<GraphicsPipeline>& replacement) {
      if (pipeline)
      {
        logicalDevice->retire(std::move(pipeline));
      }

      pipeline = std::move(replacement);
    };

    replace(m_alphaPipeline, alpha);
    replace(m_additivePipeline, additive);
    replace(m_foggedAlphaPipeline, foggedAlpha);
    replace(m_foggedAdditivePipeline, foggedAdditive);
  }

  const GraphicsPipeline& ParticlePipeline::drawPipeline(const bool additive,
                                                         const bool fogged) const
  {
    if (fogged)
    {
      return additive ? *m_foggedAdditivePipeline : *m_foggedAlphaPipeline;
    }

    return additive ? *m_additivePipeline : *m_alphaPipeline;
  }

  void ParticlePipeline::recordViewUniforms(const RenderInfo& renderInfo) const
  {
    const CameraUniform camera {
      .view = renderInfo.viewMatrix,
      .proj = renderInfo.getJitteredProjectionMatrix(),
      .sorted = renderInfo.sortParticles ? 1u : 0u
    };

    m_cameraUniform->recordUpdate(*renderInfo.commandBuffer, renderInfo.currentFrame, &camera);
  }

  void ParticlePipeline::compute(const std::shared_ptr<CommandBuffer>& commandBuffer,
                                 const uint32_t currentFrame,
                                 const std::vector<ParticleSystemSubmission>* submissions) const
  {
    if (submissions->empty())
    {
      return;
    }

    const GpuProfileScope particlesScope(*commandBuffer, "Particles");

    // The previous frames' simulation steps wrote the buffers this one reads
    storageWriteBarrier(*commandBuffer, vk::PipelineStageFlagBits2::eComputeShader,
                        vk::AccessFlagBits2::eShaderStorageRead | vk::AccessFlagBits2::eShaderStorageWrite);

    commandBuffer->bindPipeline(vk::PipelineBindPoint::eCompute, ComputePipeline::m_pipeline);

    recordUpdatePass(*commandBuffer, currentFrame, *submissions);

    // The spawn pass reads the dead lists and counters and appends to the alive lists
    storageWriteBarrier(*commandBuffer, vk::PipelineStageFlagBits2::eComputeShader,
                        vk::AccessFlagBits2::eShaderStorageRead | vk::AccessFlagBits2::eShaderStorageWrite);

    recordSpawnPass(*commandBuffer, currentFrame, *submissions);

    recordReadbacks(*commandBuffer, currentFrame, *submissions);

    // The host reads the readbacks, and writes the counters again, when the frame's slot comes around again
    writeBarrier(*commandBuffer,
                 vk::PipelineStageFlagBits2::eComputeShader | vk::PipelineStageFlagBits2::eCopy,
                 vk::AccessFlagBits2::eShaderStorageWrite | vk::AccessFlagBits2::eTransferWrite,
                 vk::PipelineStageFlagBits2::eHost, vk::AccessFlagBits2::eHostRead);
  }

  void ParticlePipeline::recordReadbacks(const CommandBuffer& commandBuffer,
                                         const uint32_t currentFrame,
                                         const std::vector<ParticleSystemSubmission>& submissions) const
  {
    storageWriteBarrier(commandBuffer, vk::PipelineStageFlagBits2::eCopy, vk::AccessFlagBits2::eTransferRead);

    for (const ParticleSystemSubmission& submission : submissions)
    {
      const ParticleSystem& system = *submission.system;
      const ParticleSystem::CountReadback count = system.getCountReadback(currentFrame);

      const vk::BufferCopy countRegion {
        .srcOffset = offsetof(ParticleCounters, instanceCount),
        .dstOffset = count.offset,
        .size = sizeof(uint32_t)
      };

      commandBuffer.copyBuffer(system.getCounterBuffer(currentFrame), count.buffer, countRegion);

      if (const vk::Buffer readback = system.getReadbackBuffer())
      {
        const vk::BufferCopy region { .size = system.getParticleBufferSize() };

        commandBuffer.copyBuffer(system.getParticleBuffer(currentFrame), readback, region);
      }
    }
  }

  void ParticlePipeline::recordUpdatePass(const CommandBuffer& commandBuffer,
                                          const uint32_t currentFrame,
                                          const std::vector<ParticleSystemSubmission>& submissions) const
  {
    // Advance every slot and list the dead and the live ones
    commandBuffer.pushConstants(ComputePipeline::m_pipelineLayout, vk::ShaderStageFlagBits::eCompute, 0,
                                PARTICLE_PASS_UPDATE);

    for (const ParticleSystemSubmission& submission : submissions)
    {
      bindSystem(commandBuffer, *submission.system, currentFrame);

      commandBuffer.dispatch(particleGroupCount(submission.system->getCapacity()), 1, 1);
    }
  }

  void ParticlePipeline::recordSpawnPass(const CommandBuffer& commandBuffer,
                                         const uint32_t currentFrame,
                                         const std::vector<ParticleSystemSubmission>& submissions) const
  {
    commandBuffer.pushConstants(ComputePipeline::m_pipelineLayout, vk::ShaderStageFlagBits::eCompute, 0,
                                PARTICLE_PASS_SPAWN);

    for (const ParticleSystemSubmission& submission : submissions)
    {
      const uint32_t spawns = submission.system->getStepSpawnCount();

      if (spawns == 0)
      {
        continue;
      }

      bindSystem(commandBuffer, *submission.system, currentFrame);

      commandBuffer.dispatch(particleGroupCount(spawns), 1, 1);
    }
  }

  void ParticlePipeline::recordSort(const RenderInfo& renderInfo,
                                    const std::vector<ParticleSystemSubmission>& submissions) const
  {
    const Frustum frustum = Frustum::fromViewProjection(renderInfo.getProjectionMatrix() * renderInfo.viewMatrix);

    const auto sorts = [&](const ParticleSystemSubmission& submission) {
      return !submission.system->isAdditive() && isDrawnIn(submission, renderInfo, frustum);
    };

    if (!renderInfo.sortParticles || !std::ranges::any_of(submissions, sorts))
    {
      return;
    }

    const CommandBuffer& commandBuffer = *renderInfo.commandBuffer;
    const GpuProfileScope sortScope(commandBuffer, "Particle sort");

    // Earlier views' draws read the lists, and a readback copied one
    const vk::MemoryBarrier2 beforeSort {
      .srcStageMask = vk::PipelineStageFlagBits2::eVertexShader | vk::PipelineStageFlagBits2::eComputeShader |
                      vk::PipelineStageFlagBits2::eCopy,
      .srcAccessMask = vk::AccessFlagBits2::eShaderStorageRead | vk::AccessFlagBits2::eShaderStorageWrite |
                       vk::AccessFlagBits2::eTransferRead,
      .dstStageMask = vk::PipelineStageFlagBits2::eComputeShader,
      .dstAccessMask = vk::AccessFlagBits2::eShaderStorageRead | vk::AccessFlagBits2::eShaderStorageWrite
    };

    commandBuffer.pipelineBarrier({ .memoryBarrierCount = 1, .pMemoryBarriers = &beforeSort });

    m_sortPipeline->bind(commandBuffer);

    const glm::vec4 depthRow(renderInfo.viewMatrix[0][2], renderInfo.viewMatrix[1][2], renderInfo.viewMatrix[2][2],
                             renderInfo.viewMatrix[3][2]);

    for (const ParticleSystemSubmission& submission : submissions)
    {
      if (sorts(submission))
      {
        m_sortPipeline->record(commandBuffer, *submission.system, renderInfo.currentFrame, depthRow,
                               renderInfo.viewMask);
      }
    }

    // The view's draws read the lists
    storageWriteBarrier(commandBuffer, vk::PipelineStageFlagBits2::eVertexShader,
                        vk::AccessFlagBits2::eShaderStorageRead);
  }

  void ParticlePipeline::render(const RenderInfo* renderInfo,
                                const std::vector<ParticleSystemSubmission>* submissions) const
  {
    const GpuProfileScope particlesScope(*renderInfo->commandBuffer, "Particles");

    const Frustum frustum = Frustum::fromViewProjection(renderInfo->getProjectionMatrix() * renderInfo->viewMatrix);

    auto& [drawn, items, order] = m_drawScratch[renderInfo->viewMask.getSlot()];

    drawn.clear();
    items.clear();

    for (const ParticleSystemSubmission& submission : *submissions)
    {
      if (isDrawnIn(submission, *renderInfo, frustum))
      {
        drawn.push_back(&submission);
        items.push_back({ submission.system->isAdditive(),
                                glm::distance(renderInfo->viewPosition, systemCenter(submission)) });
      }
    }

    order.resize(items.size());

    particleSystemDrawOrder(items, order);

    const GraphicsPipeline* bound = nullptr;
    for (const uint32_t index : order)
    {
      const ParticleSystem& system = *drawn[index]->system;
      const GraphicsPipeline& pipeline = drawPipeline(system.isAdditive(), static_cast<bool>(renderInfo->fogSet));

      if (&pipeline != bound)
      {
        bindDrawPipeline(pipeline, *renderInfo);

        bound = &pipeline;
      }

      pipeline.bindDescriptorSet(renderInfo->commandBuffer, system.getDescriptorSet(renderInfo->currentFrame), 0);

      // The step wrote the live count into the draw's instance count
      renderInfo->commandBuffer->drawIndirect(system.getCounterBuffer(renderInfo->currentFrame), 0, 1,
                                              sizeof(ParticleCounters));
    }
  }

  void ParticlePipeline::bindDrawPipeline(const GraphicsPipeline& pipeline,
                                          const RenderInfo& renderInfo) const
  {
    pipeline.bind(renderInfo.commandBuffer);

    pipeline.bindDescriptorSet(renderInfo.commandBuffer,
                               m_cameraDescriptorSet->getDescriptorSet(renderInfo.currentFrame), 1);

    if (renderInfo.fogSet)
    {
      pipeline.bindDescriptorSet(renderInfo.commandBuffer, renderInfo.fogSet, 2);
    }
  }

  void ParticlePipeline::bindSystem(const CommandBuffer& commandBuffer,
                                    const ParticleSystem& system,
                                    const uint32_t currentFrame) const
  {
    commandBuffer.bindDescriptorSets(
      vk::PipelineBindPoint::eCompute,
      ComputePipeline::m_pipelineLayout,
      0,
      { system.getDescriptorSet(currentFrame) }
    );
  }

  void ParticlePipeline::createCameraDescriptorSet(const std::shared_ptr<LogicalDevice>& logicalDevice,
                                                   const vk::DescriptorPool descriptorPool)
  {
    m_cameraDescriptorSet = std::make_shared<DescriptorSet>(logicalDevice, descriptorPool, cameraLayoutBindings);
    m_cameraDescriptorSet->updateDescriptorSets([this](const vk::DescriptorSet descriptorSet, const size_t frame)
    {
      return m_cameraUniform->getDescriptorSet(0, descriptorSet, frame);
    });
  }

  std::unique_ptr<GraphicsPipeline> ParticlePipeline::createGraphicsPipeline(
    const std::shared_ptr<LogicalDevice>& logicalDevice,
    const vk::DescriptorSetLayout particleSystemDescriptorSetLayout,
    const vk::PipelineColorBlendStateCreateInfo& colorBlendState,
    const char* fragmentShader,
    const vk::DescriptorSetLayout fogDescriptorSetLayout) const
  {
    GraphicsPipelineOptions options {
      .shaders {
        .vertexShader = "assets/shaders/particles/Particle.vert.spv",
        .fragmentShader = fragmentShader
      },
      .states {
        .colorBlendState = colorBlendState,
        .depthStencilState = gps::depthStencilStateTestOnly,
        .dynamicState = gps::dynamicState,
        .inputAssemblyState = gps::inputAssemblyStateTriangleList,
        .multisampleState = gps::getMultsampleState(logicalDevice),
        .rasterizationState = gps::rasterizationStateNoCull,
        .vertexInputState = gps::vertexInputStateRaw,
        .viewportState = gps::viewportState
      },
      .descriptorSetLayouts {
        particleSystemDescriptorSetLayout,
        m_cameraDescriptorSet->getDescriptorSetLayout()
      }
    };

    if (fogDescriptorSetLayout)
    {
      options.descriptorSetLayouts.push_back(fogDescriptorSetLayout);
    }

    return std::make_unique<GraphicsPipeline>(logicalDevice, options);
  }

} // namespace vke
