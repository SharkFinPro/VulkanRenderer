#include "SkinningPass.h"
#include "components/assets/objects/Model.h"
#include "components/assets/objects/RenderObject.h"
#include "components/assets/objects/RigSkin.h"
#include "components/assets/objects/RiggedObject.h"
#include "components/assets/objects/SkinGeometry.h"
#include "components/commandBuffer/CommandBuffer.h"
#include "components/logicalDevice/LogicalDevice.h"
#include "components/profiler/Profiler.h"
#include "components/pipelines/implementations/SkinningPipeline.h"
#include <glm/mat4x4.hpp>
#include <utility>

namespace vke {

  namespace {

    constexpr size_t s_minimumJoints = 256;

    static_assert(maxSkinVertices <= SkinningPipeline::s_maxVertices);

    void recordBarrier(const CommandBuffer& commandBuffer,
                       const vk::MemoryBarrier2& barrier)
    {
      commandBuffer.pipelineBarrier({ .memoryBarrierCount = 1, .pMemoryBarriers = &barrier });
    }

  } // namespace

  SkinningPass::SkinningPass(std::shared_ptr<LogicalDevice> logicalDevice)
    : m_logicalDevice(std::move(logicalDevice)),
      m_jointMatrices(m_logicalDevice->getMaxFramesInFlight())
  {}

  void SkinningPass::record(const CommandBuffer& commandBuffer,
                            const SkinningPipeline& pipeline,
                            const std::span<const std::shared_ptr<RiggedObject>> rigs,
                            const uint32_t currentFrame)
  {
    const size_t jointCount = countOutdatedJoints(rigs);

    if (jointCount == 0)
    {
      return;
    }

    // May run out of memory, and then the rigs are still to be skinned
    JointMatrices& matrices = m_jointMatrices[currentFrame];
    reserve(matrices, jointCount);

    collectChanged(rigs);

    const GpuProfileScope scope(commandBuffer, "Skinning");

    // Each rig has one set of vertices for all frames in flight: what earlier ones drew of them is done on this queue
    // before they are written again
    recordBarrier(commandBuffer, {
      .srcStageMask = vk::PipelineStageFlagBits2::eVertexInput | vk::PipelineStageFlagBits2::eComputeShader,
      .srcAccessMask = vk::AccessFlagBits2::eShaderStorageWrite,
      .dstStageMask = vk::PipelineStageFlagBits2::eComputeShader,
      .dstAccessMask = vk::AccessFlagBits2::eShaderStorageWrite
    });

    skinChanged(commandBuffer, pipeline, matrices);

    recordBarrier(commandBuffer, {
      .srcStageMask = vk::PipelineStageFlagBits2::eComputeShader,
      .srcAccessMask = vk::AccessFlagBits2::eShaderStorageWrite,
      .dstStageMask = vk::PipelineStageFlagBits2::eVertexInput,
      .dstAccessMask = vk::AccessFlagBits2::eVertexAttributeRead
    });
  }

  size_t SkinningPass::countOutdatedJoints(const std::span<const std::shared_ptr<RiggedObject>> rigs)
  {
    size_t count = 0;

    for (const std::shared_ptr<RiggedObject>& rig : rigs)
    {
      count += rig->m_skinOutdated ? rig->m_skin->getJoints().size() : 0;
    }

    return count;
  }

  void SkinningPass::collectChanged(const std::span<const std::shared_ptr<RiggedObject>> rigs)
  {
    m_changed.clear();

    for (const std::shared_ptr<RiggedObject>& rig : rigs)
    {
      if (std::exchange(rig->m_skinOutdated, false))
      {
        m_changed.push_back(rig.get());
      }
    }
  }

  void SkinningPass::skinChanged(const CommandBuffer& commandBuffer,
                                 const SkinningPipeline& pipeline,
                                 const JointMatrices& matrices) const
  {
    pipeline.bind(commandBuffer);

    size_t first = 0;

    for (const RiggedObject* rig : m_changed)
    {
      const SkinGeometry& skin = *rig->m_skin;
      const size_t count = skin.getJoints().size();

      resolveSkinMatrices(skin.getJoints(), rig->m_pose, { matrices.buffer.data<glm::mat4>() + first, count });

      pipeline.skin(commandBuffer, {
        .rest = skin.getRestAddress(),
        .skin = skin.getInfluencesAddress(),
        .joints = matrices.address + first * sizeof(glm::mat4),
        .posed = rig->m_parts.back()->getModel()->getVertexBufferAddress(),
        .vertexCount = skin.getVertexCount()
      });

      first += count;
    }
  }

  void SkinningPass::reserve(JointMatrices& matrices,
                             const size_t count) const
  {
    if (matrices.buffer.reserve(m_logicalDevice, count, sizeof(glm::mat4), s_minimumJoints,
                                vk::BufferUsageFlagBits::eShaderDeviceAddress))
    {
      matrices.address = m_logicalDevice->getBufferDeviceAddress(matrices.buffer.getBufferInfo().buffer);
    }
  }

} // namespace vke
