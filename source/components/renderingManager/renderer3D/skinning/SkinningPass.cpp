#include "SkinningPass.h"
#include "RigVisibility.h"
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
#include "utilities/LodSelection.h"
#include "utilities/ParallelRanges.h"
#include "utilities/PoseTurns.h"
#include <glm/geometric.hpp>
#include <glm/mat4x4.hpp>
#include <glm/vec3.hpp>
#include <algorithm>
#include <utility>

namespace vke {

  namespace {

    constexpr size_t s_minimumMatrices = 256;
    // Rigs whose poses a worker has to find worth starting for
    constexpr uint32_t s_poseGrain = 32;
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

  void SkinningPass::prepare(const std::span<const std::shared_ptr<RiggedObject>> rigs,
                             const Frame& frame)
  {
    // A frame that is given up from here on, for whatever reason, has the rigs skinned anew
    m_submissions.record();
    renewLost(rigs);
    collectChanged(rigs, frame);
  }

  void SkinningPass::record(const CommandBuffer& commandBuffer,
                            const SkinningPipeline& pipeline,
                            const uint32_t frameInFlight)
  {
    if (m_changed.empty())
    {
      return;
    }

    PoseInputs& inputs = m_poseInputs[frameInFlight];
    reserve(inputs, m_matrixCount);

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
        rig->m_posedVertices = {};
        rig->m_blasRefits = {};
      }
    }
  }

  size_t SkinningPass::countMatrices(const RiggedObject& rig)
  {
    return rig.m_skin->getJoints().size() +
           (rig.m_shownWeights.size() + s_weightsPerMatrix - 1) / s_weightsPerMatrix;
  }

  uint32_t SkinningPass::intervalOf(const RiggedObject& rig,
                                    const PoseFrame& frame)
  {
    // A rig of rigid parts alone costs the GPU nothing to pose, and without a view there is no telling how large it is
    if (!frame.rate.isEnabled() || !rig.m_skin || frame.cameras.empty())
    {
      return 1;
    }

    AABB bounds;

    for (const std::shared_ptr<RenderObject>& part : rig.m_parts)
    {
      const AABB box = transformAABB(part->getModel()->getBounds(), part->getModelMatrix());
      bounds.expand(box.min);
      bounds.expand(box.max);
    }

    const glm::vec3 diagonal = bounds.max - bounds.min;
    // In every view, as its shadow and reflection can be where the rig is not drawn
    const float pixel = allowedLodErrorSquared(frame.cameras, bounds, true, [](size_t) { return true; });

    return poseInterval(glm::dot(diagonal, diagonal), pixel, frame.rate.fullRatePixels, frame.rate.slowestInterval);
  }

  void SkinningPass::takePoses(const std::span<const std::shared_ptr<RiggedObject>> rigs,
                               const PoseFrame& frame)
  {
    m_posed.clear();
    // Nothing below may fail once a rig has had its turn
    m_posed.reserve(rigs.size());

    for (const std::shared_ptr<RiggedObject>& rig : rigs)
    {
      if (rig->m_poseTurns.take(frame.count, intervalOf(*rig, frame)))
      {
        m_posed.push_back(rig.get());
      }
    }

    try
    {
      parallelRanges(frame.pool, static_cast<uint32_t>(m_posed.size()), s_poseGrain,
                     [this](const uint32_t begin, const uint32_t end) {
        for (uint32_t i = begin; i < end; ++i)
        {
          m_posed[i]->takePose();
        }
      });
    }
    catch (...)
    {
      // Some may not have got to it
      for (RiggedObject* const rig : m_posed)
      {
        rig->m_poseTurns.require();
      }

      throw;
    }
  }

  bool SkinningPass::isShown(const RiggedObject& rig,
                             const Frame& frame)
  {
    if (!frame.visibility)
    {
      return true;
    }

    const RenderObject& skinned = *rig.m_parts.back();

    return frame.visibility->shows(
      rigBounds(skinned.getModel()->getBounds(), rig.m_skinnedBounds, skinned.getModelMatrix()));
  }

  void SkinningPass::chooseLevel(RiggedObject& rig,
                                 const Frame& frame)
  {
    const std::span<const float> errors = rig.m_skin->getLodErrorsSquared();

    if (!frame.levelOfDetail.isEnabled() || errors.empty())
    {
      rig.setSkinLevel(0);

      return;
    }

    const RenderObject& skinned = *rig.m_parts.back();
    const glm::mat4 model = skinned.getModelMatrix();
    const AABB bounds = transformAABB(skinned.getModel()->getBounds(), model);

    // In every view, as its shadow and reflection can be where the rig is not drawn
    rig.m_skinLod.allow(allowedLodErrorSquared(frame.cameras, bounds, true, [](size_t) { return true; }), frame.count);
    rig.setSkinLevel(rig.m_skinLod.select(errors, largestScaleSquared(model), frame.levelOfDetail.finestLevel));
  }

  void SkinningPass::collectChanged(const std::span<const std::shared_ptr<RiggedObject>> rigs,
                                    const Frame& frame)
  {
    m_changed.clear();
    m_matrixCount = 0;

    for (const std::shared_ptr<RiggedObject>& rig : rigs)
    {
      if (!rig->m_skin || (rig->m_skinHistory.canWait() && !isShown(*rig, frame)))
      {
        continue;
      }

      // Not for one that waits, as its vertices are of the level it has
      chooseLevel(*rig, frame);

      const SkinHistory::Write write = rig->m_skinHistory.draw(frame.count, frame.velocity);

      if (write != SkinHistory::Write::none)
      {
        rig->setSkinMotion(write == SkinHistory::Write::moved);
      }

      const PosedVertices::Range vertices =
        rig->m_posedVertices.write(write, rig->m_skin->getLevels()[rig->getSkinLevel()].vertexCount);

      if (vertices.count > 0)
      {
        m_changed.push_back({ .rig = rig.get(), .vertices = vertices });
        rig->m_skinnedBounds = rig->m_parts.back()->getModel()->getBounds();
        rig->m_blasRefits.changeShape();
        m_matrixCount += countMatrices(*rig);
      }
    }
  }

  void SkinningPass::skinChanged(const CommandBuffer& commandBuffer,
                                 const SkinningPipeline& pipeline,
                                 const PoseInputs& inputs) const
  {
    pipeline.bind(commandBuffer);

    size_t first = 0;

    for (const auto& [rig, vertices] : m_changed)
    {
      const SkinGeometry& skin = *rig->m_skin;
      const SkinSmoothing& smoothing = skin.getSmoothing();
      const std::span<const float> weights = rig->m_shownWeights;
      const size_t jointCount = skin.getJoints().size();
      const bool shaped = skin.getShapeDeltasAddress() != 0 &&
                          std::ranges::any_of(weights, [](const float weight) { return weight != 0.0f; });

      resolveSkinMatrices(skin.getJoints(), rig->m_shownPose, { inputs.buffer.data<glm::mat4>() + first, jointCount });
      std::ranges::copy(weights, inputs.buffer.data<float>() + (first + jointCount) * s_weightsPerMatrix);

      pipeline.skin(commandBuffer, {
        .rest = skin.getRestAddress(),
        .skin = skin.getInfluencesAddress(),
        .joints = inputs.address + first * sizeof(glm::mat4),
        .posed = rig->m_parts.back()->getModel()->getVertexBufferAddress(),
        .firstShapeDeltas = skin.getFirstShapeDeltasAddress(),
        .shapeDeltas = skin.getShapeDeltasAddress(),
        .shapeWeights = inputs.address + (first + jointCount) * sizeof(glm::mat4),
        .vertexCount = vertices.count,
        .movedVertices = vertices.moved,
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
