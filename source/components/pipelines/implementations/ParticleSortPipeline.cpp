#include "ParticleSortPipeline.h"
#include "components/assets/particleSystems/ParticleSort.h"
#include "components/assets/particleSystems/ParticleSystem.h"
#include "components/commandBuffer/CommandBuffer.h"
#include "components/logicalDevice/LogicalDevice.h"

namespace vke {

  namespace {
    // The sort's writes so far to the given stage's reads and writes
    void barrierTo(const CommandBuffer& commandBuffer,
                   const vk::PipelineStageFlags2 dstStage,
                   const vk::AccessFlags2 dstAccess)
    {
      const vk::MemoryBarrier2 barrier {
        .srcStageMask = vk::PipelineStageFlagBits2::eComputeShader,
        .srcAccessMask = vk::AccessFlagBits2::eShaderStorageWrite,
        .dstStageMask = dstStage,
        .dstAccessMask = dstAccess
      };

      commandBuffer.pipelineBarrier({ .memoryBarrierCount = 1, .pMemoryBarriers = &barrier });
    }

    void copySortList(const CommandBuffer& commandBuffer,
                      ParticleSystem& system,
                      const uint32_t currentFrame,
                      const ViewMask view)
    {
      const vk::Buffer target = system.claimSortReadbackBuffer(view);

      if (!target)
      {
        return;
      }

      barrierTo(commandBuffer, vk::PipelineStageFlagBits2::eCopy, vk::AccessFlagBits2::eTransferRead);

      const vk::BufferCopy region { .size = system.getSortBufferSize() };

      commandBuffer.copyBuffer(system.getSortBuffer(currentFrame), target, region);
    }
  }

  ParticleSortPipeline::ParticleSortPipeline(const std::shared_ptr<LogicalDevice>& logicalDevice,
                                             const vk::DescriptorSetLayout particleSystemDescriptorSetLayout)
  {
    const ComputePipelineOptions options {
      .shaders {
        .computeShader = "assets/shaders/particles/ParticleSort.comp.spv"
      },
      .pushConstantRanges {
        {
          .stageFlags = vk::ShaderStageFlagBits::eCompute,
          .offset = 0,
          .size = sizeof(ParticleSortPush)
        }
      },
      .descriptorSetLayouts {
        particleSystemDescriptorSetLayout
      }
    };

    ComputePipeline::createPipeline(logicalDevice, options);

    setDebugName(*logicalDevice, "particlesSort");
  }

  void ParticleSortPipeline::bind(const CommandBuffer& commandBuffer) const
  {
    commandBuffer.bindPipeline(vk::PipelineBindPoint::eCompute, ComputePipeline::m_pipeline);
  }

  void ParticleSortPipeline::record(const CommandBuffer& commandBuffer,
                                    ParticleSystem& system,
                                    const uint32_t currentFrame,
                                    const glm::vec4& depthRow,
                                    const ViewMask view) const
  {
    const uint32_t n = particleSortCount(system.getCapacity());
    const uint32_t groups = particleSortGroupCount(n);

    commandBuffer.bindDescriptorSets(vk::PipelineBindPoint::eCompute, ComputePipeline::m_pipelineLayout, 0,
                                     { system.getDescriptorSet(currentFrame) });

    ParticleSortPush push { .depthRow = depthRow, .mode = PARTICLE_SORT_MODE_BUILD, .k = 0, .j = 0, .n = n };

    const auto dispatch = [&]() {
      commandBuffer.pushConstants(ComputePipeline::m_pipelineLayout, vk::ShaderStageFlagBits::eCompute, 0, push);
      commandBuffer.dispatch(groups, 1, 1);
    };

    dispatch();

    particleSortPasses(n, [&](const ParticleSortPass& pass) {
      barrierTo(commandBuffer, vk::PipelineStageFlagBits2::eComputeShader,
                vk::AccessFlagBits2::eShaderStorageRead | vk::AccessFlagBits2::eShaderStorageWrite);

      push.mode = pass.mode;
      push.k = pass.k;
      push.j = pass.j;

      dispatch();
    });

    copySortList(commandBuffer, system, currentFrame, view);
  }

} // namespace vke
