#include "RayTracer.h"
#include "foliage/FoliageTracer.h"
#include "components/assets/AssetManager.h"
#include "components/assets/objects/Cloud.h"
#include "components/assets/objects/Mesh.h"
#include "components/assets/objects/Model.h"
#include "components/assets/objects/RenderObject.h"
#include "components/assets/textures/Texture.h"
#include "components/assets/volume/VolumePalette.h"
#include "components/commandBuffer/CommandBuffer.h"
#include "components/lighting/LightingManager.h"
#include "components/logicalDevice/DeviceMemoryAllocator.h"
#include "components/logicalDevice/LogicalDevice.h"
#include "components/physicalDevice/PhysicalDevice.h"
#include "components/pipelines/GraphicsPipeline.h"
#include "components/pipelines/descriptorSets/DescriptorSet.h"
#include "components/pipelines/implementations/vertexInputs/Vertex.h"
#include "components/pipelines/pipelineManager/PipelineManager.h"
#include "components/pipelines/uniformBuffers/UniformBuffer.h"
#include "components/profiler/Profiler.h"
#include "components/renderingManager/Deferred.h"
#include "utilities/Buffers.h"
#include <glm/gtc/matrix_transform.hpp>
#include <glm/matrix.hpp>
#include <algorithm>
#include <bit>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <utility>

namespace vke {

  struct CameraUniformRT {
    glm::mat4 viewInverse;
    glm::mat4 projInverse;
    glm::mat4 projection;
    glm::vec3 viewPosition;
    // std140 packs these straight after the vec3, matching this struct's layout.
    float nearPlane;
    float farPlane;
    // The view's class bit: the cull mask of its rays
    uint32_t cullMask;
  };

  static_assert(offsetof(CameraUniformRT, cullMask) == 212, "The shaders' camera block puts cullMask after farPlane");

  namespace {
    // Smallest per-frame buffer, in elements, so a scene that grows one object at a time doesn't
    // reallocate every frame at first.
    constexpr uint32_t s_minimumCapacity = 16;

    uint32_t growCapacity(const size_t count)
    {
      return std::bit_ceil(std::max(static_cast<uint32_t>(count), s_minimumCapacity));
    }

    // Between a bottom level build and the TLAS build that reads it
    void recordBottomLevelBuildBarrier(const CommandBuffer& commandBuffer)
    {
      constexpr vk::MemoryBarrier2 barrier {
        .srcStageMask = vk::PipelineStageFlagBits2::eAccelerationStructureBuildKHR,
        .srcAccessMask = vk::AccessFlagBits2::eAccelerationStructureWriteKHR,
        .dstStageMask = vk::PipelineStageFlagBits2::eAccelerationStructureBuildKHR,
        .dstAccessMask = vk::AccessFlagBits2::eAccelerationStructureReadKHR
      };

      commandBuffer.pipelineBarrier({ .memoryBarrierCount = 1, .pMemoryBarriers = &barrier });
    }
  }

  RayTracer::RayTracer(std::shared_ptr<LogicalDevice> logicalDevice,
                       const std::shared_ptr<AssetManager>& assetManager,
                       const vk::DescriptorPool descriptorPool,
                       std::shared_ptr<UniformBuffer> skyUniform)
    : m_logicalDevice(std::move(logicalDevice)),
      m_skyUniform(std::move(skyUniform))
  {
    const uint32_t textureCapacity = m_logicalDevice->getPhysicalDevice()->getRayTracingTextureCapacity();

    const std::vector<uint32_t> maxTextures(m_logicalDevice->getMaxFramesInFlight(), textureCapacity);

    vk::DescriptorSetVariableDescriptorCountAllocateInfo variableCountInfo {
      .descriptorSetCount = static_cast<uint32_t>(maxTextures.size()),
      .pDescriptorCounts = maxTextures.data()
    };

    m_rayTracingDescriptorSet = std::make_shared<DescriptorSet>(m_logicalDevice, descriptorPool,
      assetManager->getRayTracingDescriptorSetLayout(), &variableCountInfo);

    m_cameraUniformRT = std::make_shared<UniformBuffer>(m_logicalDevice, sizeof(CameraUniformRT));

    m_cloudUniform = std::make_shared<UniformBuffer>(m_logicalDevice, sizeof(CloudUniform));

    m_volumePalettes.reserve(s_maxTracedVolumePalettes);

    m_textureSlots.reserve(textureCapacity);
    m_textureImageInfos.reserve(textureCapacity);

    m_frameResources.resize(m_logicalDevice->getMaxFramesInFlight());

    m_foliageTracer = std::make_unique<FoliageTracer>(m_logicalDevice);
  }

  RayTracer::~RayTracer() = default;

  bool RayTracer::prepare(const RenderInfo* renderInfo,
                          const std::shared_ptr<PipelineManager>& pipelineManager,
                          const std::vector<std::shared_ptr<RenderObject>>& renderObjects,
                          const std::span<const uint32_t> objectInstanceMasks,
                          const std::span<const float> objectAlphaCutoffs,
                          const std::shared_ptr<Cloud>& cloud,
                          const std::span<const TracedVolumeChunk> volumeChunks,
                          const FoliageSubmissions& foliage)
  {
    assert(objectInstanceMasks.size() == renderObjects.size());
    assert(objectAlphaCutoffs.size() == renderObjects.size());

    m_objectAlphaCutoffs = objectAlphaCutoffs;

    if (renderObjects.empty() && !cloud && volumeChunks.empty() && foliage.empty())
    {
      return false;
    }

    // Records nothing when every submission is empty (a fern without fronds), so it can go first
    bool tracesFoliage = false;
    {
      const GpuProfileScope foliageScope(*renderInfo->commandBuffer, "Foliage");

      tracesFoliage = m_foliageTracer->record(renderInfo, *pipelineManager, foliage);
    }

    // A TLAS with no instances may never have been created
    if (renderObjects.empty() && !cloud && volumeChunks.empty() && !tracesFoliage)
    {
      return false;
    }

    const bool copiedGeometry = buildAccelerationStructures(renderInfo, renderObjects, objectInstanceMasks, cloud,
                                                            volumeChunks, tracesFoliage);

    recordTraceInputBarrier(renderInfo, copiedGeometry);

    updateCloudUniform(renderInfo->currentFrame, cloud);

    // Before any view binds the set: a set is not rewritten once it was bound in the command buffer being recorded
    updateRTDescriptorSet(renderInfo->currentFrame);

    return true;
  }

  bool RayTracer::buildAccelerationStructures(const RenderInfo* renderInfo,
                                              const std::vector<std::shared_ptr<RenderObject>>& renderObjects,
                                              const std::span<const uint32_t> objectInstanceMasks,
                                              const std::shared_ptr<Cloud>& cloud,
                                              const std::span<const TracedVolumeChunk> volumeChunks,
                                              const bool tracesFoliage)
  {
    auto& frame = m_frameResources[renderInfo->currentFrame];

    // The merged geometry's BLAS, when it is rebuilt, the static shadow BLAS, likewise, and the frame's TLAS
    const GpuProfileScope accelerationStructureScope(*renderInfo->commandBuffer, "Acceleration structures");

    const bool copiedGeometry = updateMergedGeometry(renderInfo, renderObjects);

    updateMeshInfos(frame, renderObjects);

    updateVolumeChunkInfos(frame, volumeChunks);

    updateFoliageGeometryInfos(frame, tracesFoliage, renderInfo->currentFrame);

    updateStaticShadows(renderInfo, renderObjects, objectInstanceMasks);

    buildTLAS(renderInfo, renderObjects, objectInstanceMasks, cloud, volumeChunks, tracesFoliage);

    return copiedGeometry;
  }

  void RayTracer::updateCloudUniform(const uint32_t currentFrame,
                                     const std::shared_ptr<Cloud>& cloud) const
  {
    CloudUniform uniform;

    if (cloud)
    {
      uniform = cloud->getUniformData();
      uniform.translation = cloud->getTranslation();
      uniform.scale = cloud->getScale();
      // A flat box has no inverse to march in, and no ray sees it either
      uniform.enabled = uniform.scale.x * uniform.scale.y * uniform.scale.z != 0.0f ? 1 : 0;
    }

    m_cloudUniform->update(currentFrame, &uniform);
  }

  void RayTracer::recordViewUniforms(const RenderInfo& renderInfo,
                                     const uint32_t cullMask) const
  {
    const auto projectionMatrix = renderInfo.getJitteredProjectionMatrix();

    const CameraUniformRT cameraUBORT {
      .viewInverse = glm::inverse(renderInfo.viewMatrix),
      .projInverse = glm::inverse(projectionMatrix),
      .projection = projectionMatrix,
      .viewPosition = renderInfo.viewPosition,
      .nearPlane = renderInfo.nearPlane,
      .farPlane = renderInfo.farPlane,
      .cullMask = cullMask
    };

    m_cameraUniformRT->recordUpdate(*renderInfo.commandBuffer, renderInfo.currentFrame, &cameraUBORT);
  }

  void RayTracer::traceView(const RenderInfo* renderInfo,
                            const std::shared_ptr<PipelineManager>& pipelineManager,
                            const std::shared_ptr<LightingManager>& lightingManager,
                            const vk::DescriptorSet outputDescriptorSet)
  {
    pipelineManager->bindRayTracingPipelineDescriptorSet(
      renderInfo->commandBuffer,
      m_rayTracingDescriptorSet->getDescriptorSet(renderInfo->currentFrame),
      0
    );

    pipelineManager->bindRayTracingPipelineDescriptorSet(
      renderInfo->commandBuffer,
      lightingManager->getLightingDescriptorSet()->getDescriptorSet(renderInfo->currentFrame),
      1
    );

    pipelineManager->bindRayTracingPipelineDescriptorSet(renderInfo->commandBuffer, outputDescriptorSet, 2);

    {
      const GpuProfileScope traceScope(*renderInfo->commandBuffer, "Trace");

      pipelineManager->doRayTracing(renderInfo->commandBuffer, renderInfo->extent);
    }
  }

  void RayTracer::shadeView(const RenderInfo* renderInfo,
                            const std::shared_ptr<PipelineManager>& pipelineManager,
                            const std::shared_ptr<LightingManager>& lightingManager,
                            const vk::DescriptorSet outputDescriptorSet,
                            const vk::DescriptorSet gbufferDescriptorSet) const
  {
    const RayQueryShadingSets sets {
      .rayTracing = m_rayTracingDescriptorSet->getDescriptorSet(renderInfo->currentFrame),
      .lighting = lightingManager->getLightingDescriptorSet()->getDescriptorSet(renderInfo->currentFrame),
      .output = outputDescriptorSet,
      .gbuffer = gbufferDescriptorSet
    };

    // The jittered projection, which rasterized the G-buffer
    DeferredLightingPush push;
    if (gbufferDescriptorSet)
    {
      push = makeDeferredLightingPush(renderInfo->getJitteredProjectionMatrix(), renderInfo->viewMatrix,
                                      renderInfo->extent.width, renderInfo->extent.height);
    }

    // The same name as the pipeline's span, so the two are compared as one
    const GpuProfileScope traceScope(*renderInfo->commandBuffer, "Trace");

    pipelineManager->recordRayQueryShading(*renderInfo->commandBuffer, sets, gbufferDescriptorSet ? &push : nullptr,
                                           renderInfo->rayFeatures, renderInfo->extent);
  }

  void RayTracer::recordTraceInputBarrier(const RenderInfo* renderInfo,
                                          const bool copiedGeometry)
  {
    // Host writes (instances, mesh infos) are made visible to the device by the queue submission itself. The
    // copy barrier is only recorded in the frame that uploaded the merged geometry; later frames read it
    // without one, which is still ordered because a barrier's second scope covers every later command
    // submitted to the same queue.
    // The traces run in the ray tracing pipeline or, for ray query shading, in compute
    constexpr auto traceStages = vk::PipelineStageFlagBits2::eRayTracingShaderKHR |
                                 vk::PipelineStageFlagBits2::eComputeShader;

    const std::array memoryBarriers {
      vk::MemoryBarrier2 {
        .srcStageMask = vk::PipelineStageFlagBits2::eAccelerationStructureBuildKHR,
        .srcAccessMask = vk::AccessFlagBits2::eAccelerationStructureWriteKHR,
        .dstStageMask = traceStages,
        .dstAccessMask = vk::AccessFlagBits2::eAccelerationStructureReadKHR
      },
      vk::MemoryBarrier2 {
        .srcStageMask = vk::PipelineStageFlagBits2::eCopy,
        .srcAccessMask = vk::AccessFlagBits2::eTransferWrite,
        .dstStageMask = traceStages,
        .dstAccessMask = vk::AccessFlagBits2::eShaderStorageRead
      }
    };

    const vk::DependencyInfo dependencyInfo {
      .memoryBarrierCount = copiedGeometry ? 2u : 1u,
      .pMemoryBarriers = memoryBarriers.data()
    };

    renderInfo->commandBuffer->pipelineBarrier(dependencyInfo);
  }

  void RayTracer::buildTLAS(const RenderInfo* renderInfo,
                            const std::vector<std::shared_ptr<RenderObject>>& renderObjects,
                            const std::span<const uint32_t> objectInstanceMasks,
                            const std::shared_ptr<Cloud>& cloud,
                            const std::span<const TracedVolumeChunk> volumeChunks,
                            const bool tracesFoliage)
  {
    auto& frame = m_frameResources[renderInfo->currentFrame];

    const auto instanceCount = static_cast<uint32_t>(renderObjects.size() + volumeChunks.size() + (cloud ? 1 : 0) +
                                                     (tracesFoliage ? 1 : 0) + (*m_staticShadowBlas ? 1 : 0));

    reserveTLAS(frame, instanceCount);

    populateInstances(static_cast<vk::AccelerationStructureInstanceKHR*>(frame.instances.data), renderObjects,
                      objectInstanceMasks, cloud,
                      volumeChunks, tracesFoliage, renderInfo->currentFrame);

    const vk::AccelerationStructureGeometryInstancesDataKHR instancesData {
      .arrayOfPointers = vk::False,
      .data = frame.instancesAddress
    };

    const vk::AccelerationStructureGeometryKHR geometry {
      .geometryType = vk::GeometryTypeKHR::eInstances,
      .geometry = instancesData
    };

    // Flags must match the ones reserveTLAS queried the sizes with.
    vk::AccelerationStructureBuildGeometryInfoKHR buildGeometryInfo {
      .type = vk::AccelerationStructureTypeKHR::eTopLevel,
      .flags = vk::BuildAccelerationStructureFlagBitsKHR::ePreferFastTrace,
      .mode = vk::BuildAccelerationStructureModeKHR::eBuild,
      .dstAccelerationStructure = *frame.tlas,
      .geometryCount = 1,
      .pGeometries = &geometry
    };
    buildGeometryInfo.scratchData.deviceAddress = frame.scratchAddress;

    const vk::AccelerationStructureBuildRangeInfoKHR buildRangeInfo {
      .primitiveCount = instanceCount,
      .primitiveOffset = 0,
      .firstVertex = 0,
      .transformOffset = 0
    };

    renderInfo->commandBuffer->buildAccelerationStructure(buildGeometryInfo, &buildRangeInfo);
  }

  void RayTracer::reserveTLAS(FrameResources& frame,
                              const uint32_t instanceCount) const
  {
    if (instanceCount <= frame.instanceCapacity)
    {
      return;
    }

    const uint32_t capacity = growCapacity(instanceCount);

    // Cleared until everything below exists, so a failed allocation is retried on the next call.
    frame.instanceCapacity = 0;

    reserveMappedBuffer(
      frame.instances,
      capacity * sizeof(vk::AccelerationStructureInstanceKHR),
      vk::BufferUsageFlagBits::eShaderDeviceAddress | vk::BufferUsageFlagBits::eAccelerationStructureBuildInputReadOnlyKHR
    );
    frame.instancesAddress = m_logicalDevice->getBufferDeviceAddress(*frame.instances.buffer);

    // Sizes for the capacity hold for any build of up to that many instances.
    const auto buildSizesInfo = getTLASBuildSizes(capacity);

    recreateTLAS(frame, buildSizesInfo.accelerationStructureSize);

    reserveScratch(frame, buildSizesInfo.buildScratchSize);

    frame.instanceCapacity = capacity;
  }

  vk::AccelerationStructureBuildSizesInfoKHR RayTracer::getTLASBuildSizes(const uint32_t instanceCount) const
  {
    const vk::AccelerationStructureGeometryKHR geometry {
      .geometryType = vk::GeometryTypeKHR::eInstances,
      .geometry = vk::AccelerationStructureGeometryInstancesDataKHR {
        .arrayOfPointers = vk::False
      }
    };

    const vk::AccelerationStructureBuildGeometryInfoKHR buildGeometryInfo {
      .type = vk::AccelerationStructureTypeKHR::eTopLevel,
      .flags = vk::BuildAccelerationStructureFlagBitsKHR::ePreferFastTrace,
      .mode = vk::BuildAccelerationStructureModeKHR::eBuild,
      .geometryCount = 1,
      .pGeometries = &geometry
    };

    vk::AccelerationStructureBuildSizesInfoKHR buildSizesInfo{};
    m_logicalDevice->getAccelerationStructureBuildSizes(buildGeometryInfo, instanceCount, buildSizesInfo);

    return buildSizesInfo;
  }

  void RayTracer::recreateTLAS(FrameResources& frame,
                               const vk::DeviceSize size) const
  {
    // Retired rather than destroyed, so nothing here depends on which frames could still be using them.
    struct RetiredTLAS {
      DeviceBuffer buffer;
      // Declared last so it is destroyed before the buffer backing it.
      vk::raii::AccelerationStructureKHR tlas = nullptr;
    };

    if (*frame.tlas)
    {
      m_logicalDevice->retireHandles(RetiredTLAS { .buffer = std::move(frame.tlasBuffer), .tlas = std::move(frame.tlas) });
    }

    frame.tlas = nullptr;
    // Still here when creating the structure for it threw; the buffer goes before its memory is returned
    frame.tlasBuffer.buffer.clear();
    frame.tlasBuffer = {};

    Buffers::createBuffer(
      m_logicalDevice,
      size,
      vk::BufferUsageFlagBits::eAccelerationStructureStorageKHR | vk::BufferUsageFlagBits::eShaderDeviceAddress,
      vk::MemoryPropertyFlagBits::eDeviceLocal,
      frame.tlasBuffer.buffer,
      frame.tlasBuffer.memory
    );

    frame.tlas = m_logicalDevice->createAccelerationStructure({
      .buffer = *frame.tlasBuffer.buffer,
      .size = size,
      .type = vk::AccelerationStructureTypeKHR::eTopLevel
    });

    frame.tlasInfo = {
      .accelerationStructureCount = 1,
      .pAccelerationStructures = &*frame.tlas
    };
  }

  void RayTracer::reserveScratch(FrameResources& frame,
                                 const vk::DeviceSize size) const
  {
    if (size <= frame.scratchSize)
    {
      return;
    }

    if (*frame.scratch.buffer)
    {
      m_logicalDevice->retireHandles(std::move(frame.scratch));
    }

    frame.scratch = {};
    frame.scratchSize = 0;

    Buffers::createBuffer(
      m_logicalDevice,
      size,
      vk::BufferUsageFlagBits::eStorageBuffer | vk::BufferUsageFlagBits::eShaderDeviceAddress,
      vk::MemoryPropertyFlagBits::eDeviceLocal,
      frame.scratch.buffer,
      frame.scratch.memory
    );

    frame.scratchSize = size;
    frame.scratchAddress = m_logicalDevice->getBufferDeviceAddress(*frame.scratch.buffer);
  }

  void RayTracer::populateInstances(vk::AccelerationStructureInstanceKHR* instances,
                                    const std::vector<std::shared_ptr<RenderObject>>& renderObjects,
                                    const std::span<const uint32_t> objectInstanceMasks,
                                    const std::shared_ptr<Cloud>& cloud,
                                    const std::span<const TracedVolumeChunk> volumeChunks,
                                    const bool tracesFoliage,
                                    const uint32_t currentFrame) const
  {
    // Rays are not forced opaque, so that foliage can run its any hit shader; every other instance is opaque itself
    constexpr vk::GeometryInstanceFlagsKHR opaque = vk::GeometryInstanceFlagBitsKHR::eForceOpaque;

    populateObjectInstances(instances, renderObjects, objectInstanceMasks);

    auto instanceIndex = static_cast<uint32_t>(renderObjects.size());

    // Volume surfaces are double-sided, so their triangles are not culled by facing; their custom index is the chunk's
    // entry in the volume chunk table.
    uint32_t chunkIndex = 0;

    for (const TracedVolumeChunk& chunk : volumeChunks)
    {
      instances[instanceIndex] = makeInstance(chunk.modelMatrix, chunk.mesh->getBLAS(), chunkIndex, 2,
                                              chunk.instanceMask,
                                              vk::GeometryInstanceFlagBitsKHR::eTriangleFacingCullDisable | opaque);

      ++instanceIndex;
      ++chunkIndex;
    }

    if (cloud)
    {
      const glm::mat4 modelMatrix = glm::scale(glm::translate(glm::mat4(1.0f), cloud->getTranslation()), cloud->getScale());

      // No shadow ray meets the cloud: the receivers march its density instead (rayTracing/CloudShadow.glsl)
      instances[instanceIndex] = makeInstance(modelMatrix, cloud->getBLAS(), instanceIndex, 1, s_allViewClassesMask,
                                              opaque);

      ++instanceIndex;
    }

    // Foliage vertices are already in world space. Its leaves are seen from both sides by every view, and it casts no
    // traced shadows, as it casts no shadow maps in raster.
    if (tracesFoliage)
    {
      instances[instanceIndex] = makeInstance(glm::mat4(1.0f), m_foliageTracer->getBLAS(currentFrame), 0, 3, s_allViewClassesMask,
                                              vk::GeometryInstanceFlagBitsKHR::eTriangleFacingCullDisable);

      ++instanceIndex;
    }

    // Already in world space. No view's rays carry its only mask bit, so nothing reads a hit on it.
    if (*m_staticShadowBlas)
    {
      instances[instanceIndex] = makeInstance(glm::mat4(1.0f), *m_staticShadowBlas, 0, 0, s_shadowCasterInstanceMask,
                                              opaque);
    }
  }

  void RayTracer::populateObjectInstances(vk::AccelerationStructureInstanceKHR* instances,
                                          const std::vector<std::shared_ptr<RenderObject>>& renderObjects,
                                          const std::span<const uint32_t> objectInstanceMasks) const
  {
    for (uint32_t i = 0; i < renderObjects.size(); ++i)
    {
      const auto& renderObject = renderObjects[i];

      // A merged caster casts its shadows from the static shadow BLAS instead
      const uint32_t mask = isStaticShadowCaster(i)
        ? objectInstanceMasks[i] & ~s_shadowCasterInstanceMask
        : objectInstanceMasks[i];

      // Only a cut-out object's hits are candidates, which the any hit shader and the ray queries test against its
      // alpha. Both faces of a two-sided object are hit by the rays that cull back faces.
      vk::GeometryInstanceFlagsKHR flags = m_objectAlphaCutoffs[i] > 0.0f
        ? vk::GeometryInstanceFlagBitsKHR::eForceNoOpaque
        : vk::GeometryInstanceFlagBitsKHR::eForceOpaque;
      if (renderObject->isTwoSided())
      {
        flags |= vk::GeometryInstanceFlagBitsKHR::eTriangleFacingCullDisable;
      }

      instances[i] = makeInstance(renderObject->getModelMatrix(), renderObject->getModel()->getBLAS(), i, 0, mask, flags);
    }
  }

  void RayTracer::setStaticShadowCasterMerging(const bool merges)
  {
    m_mergesStaticShadows = merges;
    m_staticShadowRetry = s_newStaticShadowRetry;

    if (!merges)
    {
      // Between frames, so the last one may have traced it
      m_logicalDevice->retire(takeStaticShadowBLAS());
      m_staticShadowSet = {};
      m_shadowCasters.clear();
    }
  }

  bool RayTracer::isStaticShadowCaster(const size_t objectIndex) const
  {
    return *m_staticShadowBlas && m_staticShadowSet.isMerged(objectIndex);
  }

  std::shared_ptr<void> RayTracer::takeStaticShadowBLAS()
  {
    if (!*m_staticShadowBlas)
    {
      return nullptr;
    }

    struct RetiredBLAS {
      DeviceBuffer buffer;
      // Declared last so it is destroyed before the buffer backing it.
      vk::raii::AccelerationStructureKHR blas = nullptr;
    };

    auto taken = std::make_shared<RetiredBLAS>(RetiredBLAS { .buffer = std::move(m_staticShadowBlasBuffer),
                                                             .blas = std::move(m_staticShadowBlas) });
    m_staticShadowBlas = nullptr;
    m_staticShadowBlasBuffer = {};

    return taken;
  }

  void RayTracer::updateStaticShadows(const RenderInfo* renderInfo,
                                      const std::vector<std::shared_ptr<RenderObject>>& renderObjects,
                                      const std::span<const uint32_t> objectInstanceMasks)
  {
    if (!mergesStaticShadowsNow())
    {
      return;
    }

    m_shadowCasters.clear();

    for (size_t i = 0; i < renderObjects.size(); ++i)
    {
      const auto& renderObject = renderObjects[i];

      m_shadowCasters.push_back({
        .object = renderObject.get(),
        .lifetime = renderObject,
        .model = renderObject->getModel().get(),
        .matrix = renderObject->getModelMatrix(),
        .triangleCount = static_cast<uint32_t>(renderObject->getModel()->getIndices().size() / 3),
        .castsShadows = (objectInstanceMasks[i] & s_shadowCasterInstanceMask) != 0,
        .alphaCutout = m_objectAlphaCutoffs[i] > 0.0f
      });
    }

    if (m_staticShadowSet.update(m_shadowCasters))
    {
      rebuildStaticShadows(renderInfo, renderObjects);
    }
  }

  void RayTracer::rebuildStaticShadows(const RenderInfo* renderInfo,
                                       const std::vector<std::shared_ptr<RenderObject>>& renderObjects)
  {
    const GpuProfileScope scope(*renderInfo->commandBuffer, "Static shadow BLAS");

    m_staticShadowBytes = 0;

    try
    {
      buildStaticShadowBLAS(renderInfo, renderObjects);
    }
    catch (const vk::SystemError& error)
    {
      if (!isOutOfMemory(error))
      {
        m_staticShadowSet = {};
        throw;
      }

      stopMergingForMemory(error.what());
    }
    catch (...)
    {
      // Nothing was built, so nothing is merged
      m_staticShadowSet = {};
      throw;
    }
  }

  bool RayTracer::mergesStaticShadowsNow()
  {
    return m_mergesStaticShadows && m_staticShadowRetry.isDue(m_logicalDevice->getMemoryRoom());
  }

  void RayTracer::stopMergingForMemory(const char* error)
  {
    // The old BLAS was retired and no new one was recorded, so every caster keeps its own shadow bit
    m_staticShadowSet = {};
    m_shadowCasters.clear();
    m_staticShadowRetry.fail(m_staticShadowBytes);

    if (!m_warnedStaticShadowMemory)
    {
      m_warnedStaticShadowMemory = true;
      std::cerr << "Still shadow casters are not merged while memory is short (" << error << ")" << std::endl;
    }
  }

  void RayTracer::buildStaticShadowBLAS(const RenderInfo* renderInfo,
                                        const std::vector<std::shared_ptr<RenderObject>>& renderObjects)
  {
    // This frame has not used it: its TLAS, the only thing that names it, is built after this. So its memory can go to
    // the new one.
    m_logicalDevice->retireFromPreviousFrame(takeStaticShadowBLAS());

    collectStaticShadowGeometries(renderInfo->currentFrame, renderObjects);

    if (!m_shadowGeometries.empty())
    {
      recordStaticShadowBuild(renderInfo);
    }
  }

  void RayTracer::collectStaticShadowGeometries(const uint32_t currentFrame,
                                                const std::vector<std::shared_ptr<RenderObject>>& renderObjects)
  {
    m_shadowGeometries.clear();
    m_shadowBuildRanges.clear();
    m_shadowTriangleCounts.clear();

    // Per frame slot, so rewriting it never touches a build still in flight
    auto& transforms = m_frameResources[currentFrame].staticShadowTransforms;

    reserveMappedBuffer(transforms, growCapacity(renderObjects.size()) * sizeof(vk::TransformMatrixKHR),
                        vk::BufferUsageFlagBits::eShaderDeviceAddress |
                        vk::BufferUsageFlagBits::eAccelerationStructureBuildInputReadOnlyKHR);

    const vk::DeviceAddress transformsAddress = m_logicalDevice->getBufferDeviceAddress(*transforms.buffer);

    // One geometry per caster, read from its model's own buffers and placed by the build
    for (size_t i = 0; i < renderObjects.size(); ++i)
    {
      if (!m_staticShadowSet.isMerged(i))
      {
        continue;
      }

      const auto& model = renderObjects[i]->getModel();
      const size_t index = m_shadowGeometries.size();
      const auto triangleCount = static_cast<uint32_t>(model->getIndices().size() / 3);

      static_cast<vk::TransformMatrixKHR*>(transforms.data)[index] =
        toTransformMatrix(renderObjects[i]->getModelMatrix());

      auto triangles = model->getTriangles();
      triangles.transformData = transformsAddress;

      m_shadowGeometries.push_back({
        .geometryType = vk::GeometryTypeKHR::eTriangles,
        .geometry = triangles,
        .flags = vk::GeometryFlagBitsKHR::eOpaque
      });
      m_shadowBuildRanges.push_back({
        .primitiveCount = triangleCount,
        .transformOffset = static_cast<uint32_t>(index * sizeof(vk::TransformMatrixKHR))
      });
      m_shadowTriangleCounts.push_back(triangleCount);
    }
  }

  void RayTracer::recordStaticShadowBuild(const RenderInfo* renderInfo)
  {
    vk::AccelerationStructureBuildGeometryInfoKHR buildGeometryInfo {
      .type = vk::AccelerationStructureTypeKHR::eBottomLevel,
      .flags = vk::BuildAccelerationStructureFlagBitsKHR::ePreferFastTrace,
      .mode = vk::BuildAccelerationStructureModeKHR::eBuild,
      .geometryCount = static_cast<uint32_t>(m_shadowGeometries.size()),
      .pGeometries = m_shadowGeometries.data()
    };

    const auto buildSizesInfo = m_logicalDevice->getAccelerationStructureBuildSizes(buildGeometryInfo,
                                                                                   m_shadowTriangleCounts);

    m_staticShadowBytes = buildSizesInfo.accelerationStructureSize + buildSizesInfo.buildScratchSize;

    // Shadows are right without it, so only the first failure is worth waiting for the GPU
    const MemoryRecovery recovery = m_staticShadowRetry.hasFailed() ? MemoryRecovery::none : MemoryRecovery::reclaim;

    // Local until the build is recorded, so that a failed allocation leaves no unbuilt BLAS to trace
    auto blasBuffer = createDeviceBuffer(buildSizesInfo.accelerationStructureSize,
                                         vk::BufferUsageFlagBits::eAccelerationStructureStorageKHR |
                                         vk::BufferUsageFlagBits::eShaderDeviceAddress, recovery);

    auto blas = m_logicalDevice->createAccelerationStructure({
      .buffer = *blasBuffer.buffer,
      .size = buildSizesInfo.accelerationStructureSize,
      .type = vk::AccelerationStructureTypeKHR::eBottomLevel
    });

    auto scratch = createDeviceBuffer(buildSizesInfo.buildScratchSize,
                                      vk::BufferUsageFlagBits::eStorageBuffer |
                                      vk::BufferUsageFlagBits::eShaderDeviceAddress, recovery);

    buildGeometryInfo.dstAccelerationStructure = *blas;
    buildGeometryInfo.scratchData.deviceAddress = m_logicalDevice->getBufferDeviceAddress(*scratch.buffer);

    renderInfo->commandBuffer->buildAccelerationStructure(buildGeometryInfo, m_shadowBuildRanges.data());

    recordBottomLevelBuildBarrier(*renderInfo->commandBuffer);

    // Kept alive until this frame's build has run
    m_logicalDevice->retireHandles(std::move(scratch));

    m_staticShadowBlasBuffer = std::move(blasBuffer);
    m_staticShadowBlas = std::move(blas);

    m_staticShadowRetry.succeed();
  }

  RayTracer::DeviceBuffer RayTracer::createDeviceBuffer(const vk::DeviceSize size,
                                                        const vk::BufferUsageFlags usage,
                                                        const MemoryRecovery recovery) const
  {
    DeviceBuffer buffer;

    Buffers::createBuffer(m_logicalDevice, size, usage, vk::MemoryPropertyFlagBits::eDeviceLocal, buffer.buffer,
                          buffer.memory, recovery);

    return buffer;
  }

  vk::TransformMatrixKHR RayTracer::toTransformMatrix(const glm::mat4& matrix)
  {
    const glm::mat4 rowMajorMatrix = glm::transpose(matrix);

    vk::TransformMatrixKHR transformMatrix;
    std::memcpy(&transformMatrix, &rowMajorMatrix, sizeof(vk::TransformMatrixKHR));

    return transformMatrix;
  }

  vk::AccelerationStructureInstanceKHR RayTracer::makeInstance(const glm::mat4& modelMatrix,
                                                               const vk::AccelerationStructureKHR blas,
                                                               const uint32_t customIndex,
                                                               const uint32_t hitGroupOffset,
                                                               const uint32_t mask,
                                                               const vk::GeometryInstanceFlagsKHR flags) const
  {
    const vk::AccelerationStructureDeviceAddressInfoKHR accelerationStructureDeviceAddressInfo {
      .accelerationStructure = blas
    };

    // Returned by value: assigning a braced list into the mapped element is ambiguous on GCC.
    return {
      .transform = toTransformMatrix(modelMatrix),
      .instanceCustomIndex = customIndex,
      .mask = mask,
      .instanceShaderBindingTableRecordOffset = hitGroupOffset,
      .flags = static_cast<VkGeometryInstanceFlagsKHR>(flags),
      .accelerationStructureReference = m_logicalDevice->getAccelerationStructureDeviceAddress(&accelerationStructureDeviceAddressInfo)
    };
  }

  bool RayTracer::updateMergedGeometry(const RenderInfo* renderInfo,
                                       const std::vector<std::shared_ptr<RenderObject>>& renderObjects)
  {
    if (mergedGeometryIsCurrent(renderObjects))
    {
      return false;
    }

    rebuildMergedGeometry(renderInfo, renderObjects);

    return true;
  }

  bool RayTracer::mergedGeometryIsCurrent(const std::vector<std::shared_ptr<RenderObject>>& renderObjects) const
  {
    if (!*m_mergedVertexBuffer.buffer)
    {
      return false;
    }

    return std::ranges::all_of(renderObjects, [this](const auto& renderObject) {
      const auto entry = m_modelGeometry.find(renderObject->getModel().get());

      // An expired entry is a released model; a live model at the same address is a different one.
      return entry != m_modelGeometry.end() && !entry->second.model.expired();
    });
  }

  std::vector<std::shared_ptr<Model>> RayTracer::collectModelsToMerge(const std::vector<std::shared_ptr<RenderObject>>& renderObjects) const
  {
    // Models merged before stay while they are alive, so a model that stops being traced for a while and
    // comes back doesn't force another rebuild; released models drop out here.
    std::vector<std::shared_ptr<Model>> models;
    models.reserve(m_modelGeometry.size() + renderObjects.size());

    // A plain loop: clang 14 with libstdc++ 12 rejects std::views::values over an unordered_map.
    for (const auto& [modelAddress, geometry] : m_modelGeometry)
    {
      if (auto model = geometry.model.lock())
      {
        models.push_back(std::move(model));
      }
    }

    for (const auto& renderObject : renderObjects)
    {
      models.push_back(renderObject->getModel());
    }

    return models;
  }

  void RayTracer::rebuildMergedGeometry(const RenderInfo* renderInfo,
                                        const std::vector<std::shared_ptr<RenderObject>>& renderObjects)
  {
    const auto models = collectModelsToMerge(renderObjects);

    m_modelGeometry.clear();

    std::vector<Vertex> mergedVertices;
    std::vector<uint32_t> mergedIndices;

    for (const auto& model : models)
    {
      const auto [entry, inserted] = m_modelGeometry.try_emplace(model.get());
      if (!inserted)
      {
        continue;
      }

      entry->second = {
        .model = model,
        .vertexOffset = static_cast<uint32_t>(mergedVertices.size()),
        .indexOffset = static_cast<uint32_t>(mergedIndices.size())
      };

      const auto& vertices = model->getVertices();
      const auto& indices = model->getIndices();

      mergedVertices.insert(mergedVertices.end(), vertices.begin(), vertices.end());
      mergedIndices.insert(mergedIndices.end(), indices.begin(), indices.end());
    }

    // The descriptors need a buffer even when only a cloud is traced, and a buffer can't be empty.
    if (mergedVertices.empty())
    {
      mergedVertices.emplace_back();
    }

    if (mergedIndices.empty())
    {
      mergedIndices.push_back(0);
    }

    // Frames still in flight may be reading the old buffers.
    if (*m_mergedVertexBuffer.buffer)
    {
      m_logicalDevice->retireHandles(std::move(m_mergedVertexBuffer));
      m_logicalDevice->retireHandles(std::move(m_mergedIndexBuffer));
    }

    uploadStorageBuffer(renderInfo, mergedVertices.data(), mergedVertices.size() * sizeof(Vertex), m_mergedVertexBuffer);
    uploadStorageBuffer(renderInfo, mergedIndices.data(), mergedIndices.size() * sizeof(uint32_t), m_mergedIndexBuffer);

    m_vertexBufferInfo.buffer = *m_mergedVertexBuffer.buffer;
    m_indexBufferInfo.buffer = *m_mergedIndexBuffer.buffer;
  }

  void RayTracer::uploadStorageBuffer(const RenderInfo* renderInfo,
                                      const void* data,
                                      const vk::DeviceSize size,
                                      DeviceBuffer& outBuffer) const
  {
    DeviceBuffer stagingBuffer;

    Buffers::createBuffer(
      m_logicalDevice,
      size,
      vk::BufferUsageFlagBits::eTransferSrc,
      vk::MemoryPropertyFlagBits::eHostVisible | vk::MemoryPropertyFlagBits::eHostCoherent,
      stagingBuffer.buffer,
      stagingBuffer.memory
    );

    Buffers::doMappedMemoryOperation(stagingBuffer.memory, [data, size](void* ptr) {
      std::memcpy(ptr, data, size);
    });

    Buffers::createBuffer(
      m_logicalDevice,
      size,
      vk::BufferUsageFlagBits::eTransferDst | vk::BufferUsageFlagBits::eStorageBuffer,
      vk::MemoryPropertyFlagBits::eDeviceLocal,
      outBuffer.buffer,
      outBuffer.memory
    );

    renderInfo->commandBuffer->copyBuffer(*stagingBuffer.buffer, *outBuffer.buffer, vk::BufferCopy { .size = size });

    // Kept alive until this frame's copy has run.
    m_logicalDevice->retireHandles(std::move(stagingBuffer));
  }

  void RayTracer::updateMeshInfos(FrameResources& frame,
                                  const std::vector<std::shared_ptr<RenderObject>>& renderObjects)
  {
    m_textureImageInfos.clear();
    m_textureSlots.clear();

    // The descriptor needs a buffer even when only a cloud is traced.
    const size_t meshCount = std::max<size_t>(renderObjects.size(), 1);

    if (meshCount * sizeof(MeshInfo) > frame.meshInfos.size)
    {
      reserveMappedBuffer(frame.meshInfos, growCapacity(meshCount) * sizeof(MeshInfo), vk::BufferUsageFlagBits::eStorageBuffer);
      frame.meshInfoInfo.buffer = *frame.meshInfos.buffer;
    }

    auto* meshInfos = static_cast<MeshInfo*>(frame.meshInfos.data);

    if (renderObjects.empty())
    {
      meshInfos[0] = MeshInfo{};
      return;
    }

    for (size_t i = 0; i < renderObjects.size(); ++i)
    {
      const auto& renderObject = renderObjects[i];

      // updateMergedGeometry has just made sure every traced model is in the merged buffers.
      const auto& geometry = m_modelGeometry.at(renderObject->getModel().get());

      meshInfos[i] = {
        .textureTransform = renderObject->getTextureTransform(),
        .vertexOffset = geometry.vertexOffset,
        .indexOffset = geometry.indexOffset,
        .textureIndex = getTextureIndex(renderObject->getTexture().get()),
        .specularIndex = getTextureIndex(renderObject->getSpecularMap().get()),
        .reflectivity = renderObject->getReflectivity(),
        .refractivity = renderObject->getRefractivity(),
        .indexOfRefraction = renderObject->getIndexOfRefraction(),
        .flags = renderObject->isTwoSided() ? s_meshTwoSidedFlag : 0u,
        .alphaCutoff = m_objectAlphaCutoffs[i]
      };
    }
  }

  void RayTracer::updateVolumeChunkInfos(FrameResources& frame,
                                         const std::span<const TracedVolumeChunk> volumeChunks)
  {
    // The descriptor needs a buffer even when no volume surface is traced.
    const size_t chunkCount = std::max<size_t>(volumeChunks.size(), 1);

    if (chunkCount * sizeof(VolumeChunkInfo) > frame.volumeChunkInfos.size)
    {
      reserveMappedBuffer(frame.volumeChunkInfos, growCapacity(chunkCount) * sizeof(VolumeChunkInfo), vk::BufferUsageFlagBits::eStorageBuffer);
      frame.volumeChunkInfoInfo.buffer = *frame.volumeChunkInfos.buffer;
    }

    auto* infos = static_cast<VolumeChunkInfo*>(frame.volumeChunkInfos.data);

    m_volumePalettes.clear();

    if (volumeChunks.empty())
    {
      infos[0] = VolumeChunkInfo{};
      return;
    }

    for (size_t i = 0; i < volumeChunks.size(); ++i)
    {
      const uint32_t paletteIndex = getVolumePaletteIndex(volumeChunks[i].palette);

      infos[i] = {
        .vertexAddress = volumeChunks[i].mesh->getVertexBufferAddress(),
        .indexAddress = volumeChunks[i].mesh->getIndexBufferAddress(),
        .paletteDataAddress = m_volumePalettes[paletteIndex]->getDataAddress(),
        .paletteIndex = paletteIndex
      };
    }
  }

  void RayTracer::updateFoliageGeometryInfos(FrameResources& frame,
                                             const bool tracesFoliage,
                                             const uint32_t currentFrame)
  {
    const auto& geometries = m_foliageTracer->getGeometries();

    // The descriptor needs a buffer even when no foliage is traced
    const size_t geometryCount = tracesFoliage ? std::max<size_t>(geometries.size(), 1) : 1;

    if (geometryCount * sizeof(FoliageGeometryInfo) > frame.foliageGeometryInfos.size)
    {
      reserveMappedBuffer(frame.foliageGeometryInfos, growCapacity(geometryCount) * sizeof(FoliageGeometryInfo),
                          vk::BufferUsageFlagBits::eStorageBuffer);
      frame.foliageGeometryInfoInfo.buffer = *frame.foliageGeometryInfos.buffer;
    }

    auto* infos = static_cast<FoliageGeometryInfo*>(frame.foliageGeometryInfos.data);

    if (!tracesFoliage)
    {
      infos[0] = FoliageGeometryInfo{};
      return;
    }

    const vk::DeviceAddress vertices = m_foliageTracer->getVertexAddress(currentFrame);

    for (size_t i = 0; i < geometries.size(); ++i)
    {
      infos[i] = {
        .vertices = vertices,
        .firstVertex = geometries[i].range.firstVertex,
        .textureIndex = getTextureIndex(geometries[i].texture)
      };
    }
  }

  uint32_t RayTracer::getVolumePaletteIndex(const VolumePalette* palette)
  {
    const auto found = std::ranges::find(m_volumePalettes, palette);

    if (found != m_volumePalettes.end())
    {
      return static_cast<uint32_t>(found - m_volumePalettes.begin());
    }

    // Past the limit a chunk uses the first palette seen
    if (m_volumePalettes.size() >= s_maxTracedVolumePalettes)
    {
      return 0;
    }

    const size_t index = m_volumePalettes.size();

    m_volumePalettes.push_back(palette);
    m_volumePaletteImageInfos[2 * index] = palette->getAlbedoImageInfo();
    m_volumePaletteImageInfos[2 * index + 1] = palette->getSpecularImageInfo();

    return static_cast<uint32_t>(index);
  }

  uint32_t RayTracer::getTextureIndex(const Texture* texture)
  {
    const auto assignment = m_textureSlots.assign(texture);

    if (assignment.added)
    {
      m_textureImageInfos.push_back(texture->getImageInfo());
    }

    if (assignment.overflowed && !m_warnedTextureOverflow)
    {
      m_warnedTextureOverflow = true;
      std::cerr << "More than " << m_textureSlots.capacity()
                << " distinct textures traced in a frame; the extra ones show the first texture" << std::endl;
    }

    return assignment.slot;
  }

  void RayTracer::reserveMappedBuffer(MappedBuffer& mappedBuffer,
                                      const vk::DeviceSize size,
                                      const vk::BufferUsageFlags usage) const
  {
    if (size <= mappedBuffer.size)
    {
      return;
    }

    // Retired rather than destroyed, so nothing here depends on which frames could still be using it
    if (*mappedBuffer.buffer)
    {
      m_logicalDevice->retireHandles(std::move(mappedBuffer));
    }

    mappedBuffer = {};

    Buffers::createBuffer(
      m_logicalDevice,
      size,
      usage,
      vk::MemoryPropertyFlagBits::eHostVisible | vk::MemoryPropertyFlagBits::eHostCoherent,
      mappedBuffer.buffer,
      mappedBuffer.memory
    );

    mappedBuffer.data = mappedBuffer.memory.map();
    mappedBuffer.size = size;
  }

  void RayTracer::updateRTDescriptorSet(const uint32_t currentFrame)
  {
    // Only this frame's set: the others may still be in use by frames in flight.
    m_rayTracingDescriptorSet->updateDescriptorSet(currentFrame, [this, currentFrame](const vk::DescriptorSet descriptorSet, [[maybe_unused]] const size_t frame)
    {
      const uint32_t count = fillRTDescriptorWrites(descriptorSet, currentFrame);

      return vk::ArrayProxy<const vk::WriteDescriptorSet>(count, m_descriptorWrites.data());
    });
  }

  uint32_t RayTracer::fillRTDescriptorWrites(const vk::DescriptorSet descriptorSet,
                                             const uint32_t currentFrame)
  {
    const auto& frameResources = m_frameResources[currentFrame];

    auto write = [descriptorSet](const uint32_t binding, const vk::DescriptorType type) {
      return vk::WriteDescriptorSet {
        .dstSet = descriptorSet,
        .dstBinding = binding,
        .descriptorCount = 1,
        .descriptorType = type
      };
    };

    m_descriptorWrites[0] = write(0, vk::DescriptorType::eAccelerationStructureKHR);
    m_descriptorWrites[0].pNext = &frameResources.tlasInfo;

    m_descriptorWrites[1] = m_cameraUniformRT->getDescriptorSet(2, descriptorSet, currentFrame);

    m_descriptorWrites[2] = write(3, vk::DescriptorType::eStorageBuffer);
    m_descriptorWrites[2].pBufferInfo = &m_vertexBufferInfo;

    m_descriptorWrites[3] = write(4, vk::DescriptorType::eStorageBuffer);
    m_descriptorWrites[3].pBufferInfo = &m_indexBufferInfo;

    m_descriptorWrites[4] = write(5, vk::DescriptorType::eStorageBuffer);
    m_descriptorWrites[4].pBufferInfo = &frameResources.meshInfoInfo;

    m_descriptorWrites[5] = m_cloudUniform->getDescriptorSet(6, descriptorSet, currentFrame);

    m_descriptorWrites[6] = write(8, vk::DescriptorType::eStorageBuffer);
    m_descriptorWrites[6].pBufferInfo = &frameResources.volumeChunkInfoInfo;

    m_descriptorWrites[7] = write(10, vk::DescriptorType::eStorageBuffer);
    m_descriptorWrites[7].pBufferInfo = &frameResources.foliageGeometryInfoInfo;

    m_descriptorWrites[8] = m_skyUniform->getDescriptorSet(7, descriptorSet, currentFrame);

    uint32_t count = 9;

    // Partially bound: nothing is written when no volume surface is traced
    if (!m_volumePalettes.empty())
    {
      m_descriptorWrites[count] = write(9, vk::DescriptorType::eCombinedImageSampler);
      m_descriptorWrites[count].descriptorCount = static_cast<uint32_t>(2 * m_volumePalettes.size());
      m_descriptorWrites[count].pImageInfo = m_volumePaletteImageInfos.data();
      ++count;
    }

    if (!m_textureImageInfos.empty())
    {
      m_descriptorWrites[count] = write(11, vk::DescriptorType::eCombinedImageSampler);
      m_descriptorWrites[count].descriptorCount = static_cast<uint32_t>(m_textureImageInfos.size());
      m_descriptorWrites[count].pImageInfo = m_textureImageInfos.data();
      ++count;
    }

    return count;
  }

} // vke
