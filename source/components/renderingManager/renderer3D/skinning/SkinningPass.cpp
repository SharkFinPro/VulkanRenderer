#include "SkinningPass.h"
#include "components/assets/objects/Model.h"
#include "components/assets/objects/RenderObject.h"
#include "components/assets/objects/RigSkin.h"
#include "components/assets/objects/RiggedObject.h"
#include "components/assets/objects/SkinGeometry.h"
#include "components/commandBuffer/CommandBuffer.h"
#include "components/logicalDevice/LogicalDevice.h"
#include "components/physicalDevice/PhysicalDevice.h"
#include "components/profiler/Profiler.h"
#include "components/pipelines/implementations/SkinningPipeline.h"
#include <glm/mat4x4.hpp>
#include <algorithm>
#include <utility>

namespace vke {

  namespace {

    constexpr size_t s_minimumMatrices = 256;
    constexpr size_t s_weightsPerMatrix = sizeof(glm::mat4) / sizeof(float);

    static_assert(maxSkinVertices <= SkinningPipeline::s_maxVertices);

    void recordBarrier(const CommandBuffer& commandBuffer,
                       const vk::MemoryBarrier2& barrier)
    {
      commandBuffer.pipelineBarrier({ .memoryBarrierCount = 1, .pMemoryBarriers = &barrier });
    }

  } // namespace

  SkinningPass::SkinningPass(std::shared_ptr<LogicalDevice> logicalDevice)
    : m_logicalDevice(std::move(logicalDevice)),
      m_readerStages(vk::PipelineStageFlagBits2::eVertexInput),
      m_poseInputs(m_logicalDevice->getMaxFramesInFlight())
  {
    if (m_logicalDevice->getPhysicalDevice()->supportsRayTracing())
    {
      // Hits are shaded in the ray tracing pipeline or, with ray queries, in compute
      m_readerStages |= vk::PipelineStageFlagBits2::eAccelerationStructureBuildKHR |
                        vk::PipelineStageFlagBits2::eRayTracingShaderKHR |
                        vk::PipelineStageFlagBits2::eComputeShader;
    }
  }

  void SkinningPass::record(const CommandBuffer& commandBuffer,
                            const SkinningPipeline& pipeline,
                            const std::span<const std::shared_ptr<RiggedObject>> rigs,
                            const Frame& frame)
  {
    m_submissions.record();
    renewLost(rigs);

    const size_t matrixCount = countPendingMatrices(rigs, frame.velocity);

    // May run out of memory, and then the rigs are still to be skinned
    PoseInputs& inputs = m_poseInputs[frame.index];

    if (matrixCount > 0)
    {
      reserve(inputs, matrixCount);
    }

    // Also with nothing to skin, as it counts the rigs as drawn
    collectChanged(rigs, frame);

    if (m_changed.empty())
    {
      return;
    }

    const GpuProfileScope scope(commandBuffer, "Skinning");

    // Each rig has one set of vertices for all frames in flight: what earlier ones drew of them is done on this queue
    // before they are written again. What they hold is read for how far they move.
    recordBarrier(commandBuffer, {
      .srcStageMask = m_readerStages | vk::PipelineStageFlagBits2::eComputeShader,
      .srcAccessMask = vk::AccessFlagBits2::eShaderStorageWrite,
      .dstStageMask = vk::PipelineStageFlagBits2::eComputeShader,
      .dstAccessMask = vk::AccessFlagBits2::eShaderStorageRead | vk::AccessFlagBits2::eShaderStorageWrite
    });

    skinChanged(commandBuffer, pipeline, inputs);

    recordBarrier(commandBuffer, {
      .srcStageMask = vk::PipelineStageFlagBits2::eComputeShader,
      .srcAccessMask = vk::AccessFlagBits2::eShaderStorageWrite,
      .dstStageMask = m_readerStages,
      .dstAccessMask = vk::AccessFlagBits2::eVertexAttributeRead | vk::AccessFlagBits2::eShaderRead
    });
  }

  void SkinningPass::beginFrame()
  {
    m_submissions.beginFrame();
  }

  void SkinningPass::submitted()
  {
    m_submissions.submit();
  }

  void SkinningPass::renewLost(const std::span<const std::shared_ptr<RiggedObject>> rigs) const
  {
    for (const std::shared_ptr<RiggedObject>& rig : rigs)
    {
      if (rig->m_skinLosses != m_submissions.getLosses())
      {
        rig->m_skinLosses = m_submissions.getLosses();
        rig->m_skinHistory = {};
        rig->m_blasRefits = {};
      }
    }
  }

  size_t SkinningPass::countMatrices(const RiggedObject& rig)
  {
    return rig.m_skin->getJoints().size() +
           (rig.m_shapeWeights.size() + s_weightsPerMatrix - 1) / s_weightsPerMatrix;
  }

  size_t SkinningPass::countPendingMatrices(const std::span<const std::shared_ptr<RiggedObject>> rigs,
                                            const bool velocity)
  {
    size_t count = 0;

    for (const std::shared_ptr<RiggedObject>& rig : rigs)
    {
      count += rig->m_skin && rig->m_skinHistory.isPending(velocity) ? countMatrices(*rig) : 0;
    }

    return count;
  }

  void SkinningPass::collectChanged(const std::span<const std::shared_ptr<RiggedObject>> rigs,
                                    const Frame& frame)
  {
    m_changed.clear();

    for (const std::shared_ptr<RiggedObject>& rig : rigs)
    {
      if (!rig->m_skin)
      {
        continue;
      }

      const SkinHistory::Write write = rig->m_skinHistory.draw(frame.count, frame.velocity);

      if (write != SkinHistory::Write::none)
      {
        m_changed.push_back({ .rig = rig.get(), .moved = write == SkinHistory::Write::moved });
      }
    }
  }

  void SkinningPass::skinChanged(const CommandBuffer& commandBuffer,
                                 const SkinningPipeline& pipeline,
                                 const PoseInputs& inputs) const
  {
    pipeline.bind(commandBuffer);

    size_t first = 0;

    for (const auto [rig, moved] : m_changed)
    {
      const SkinGeometry& skin = *rig->m_skin;
      const SkinSmoothing& smoothing = skin.getSmoothing();
      const std::span<const float> weights = rig->m_shapeWeights;
      const size_t jointCount = skin.getJoints().size();
      const bool shaped = skin.getShapeDeltasAddress() != 0 &&
                          std::ranges::any_of(weights, [](const float weight) { return weight != 0.0f; });

      resolveSkinMatrices(skin.getJoints(), rig->m_pose, { inputs.buffer.data<glm::mat4>() + first, jointCount });
      std::ranges::copy(weights, inputs.buffer.data<float>() + (first + jointCount) * s_weightsPerMatrix);

      pipeline.skin(commandBuffer, {
        .rest = skin.getRestAddress(),
        .skin = skin.getInfluencesAddress(),
        .joints = inputs.address + first * sizeof(glm::mat4),
        .posed = rig->m_parts.back()->getModel()->getVertexBufferAddress(),
        .firstShapeDeltas = skin.getFirstShapeDeltasAddress(),
        .shapeDeltas = skin.getShapeDeltasAddress(),
        .shapeWeights = inputs.address + (first + jointCount) * sizeof(glm::mat4),
        .vertexCount = skin.getVertexCount(),
        .moved = moved ? vk::True : vk::False,
        .shaped = shaped ? vk::True : vk::False,
        .smoothed = rig->m_smoothed && smoothing.isSmoothed ? vk::True : vk::False,
        .smoothedVertices = smoothing.vertices,
        .smoothedPoints = smoothing.points,
        .smoothedParts = smoothing.parts
      });

      first += countMatrices(*rig);
    }
  }

  void SkinningPass::reserve(PoseInputs& inputs,
                             const size_t matrixCount) const
  {
    if (inputs.buffer.reserve(m_logicalDevice, matrixCount, sizeof(glm::mat4), s_minimumMatrices,
                              vk::BufferUsageFlagBits::eShaderDeviceAddress))
    {
      inputs.address = m_logicalDevice->getBufferDeviceAddress(inputs.buffer.getBufferInfo().buffer);
    }
  }

} // namespace vke
