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
#include "components/pipelines/pipelineManager/PipelineManager.h"
#include "components/pipelines/uniformBuffers/UniformBuffer.h"
#include "components/profiler/Profiler.h"
#include "components/renderingManager/Deferred.h"
#include "utilities/Buffers.h"
#include "utilities/ParallelRanges.h"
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

    // TLAS instances a worker fills at a time
    constexpr uint32_t s_instanceGrain = 1024;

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
      m_jobPool(assetManager->getJobPool()),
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
    m_tracedTextures.reserve(textureCapacity);
    m_textureImageInfos.reserve(textureCapacity);

    m_frameResources.resize(m_logicalDevice->getMaxFramesInFlight());

    m_foliageTracer = std::make_unique<FoliageTracer>(m_logicalDevice);
  }

  RayTracer::~RayTracer() = default;

  vk::DescriptorSet RayTracer::getDescriptorSet(const uint32_t currentFrame) const
  {
    return m_rayTracingDescriptorSet->getDescriptorSet(currentFrame);
  }

  bool RayTracer::prepare(const RenderInfo* renderInfo,
                          const std::shared_ptr<PipelineManager>& pipelineManager,
                          const TracedObjects& objects,
                          const std::shared_ptr<Cloud>& cloud,
                          const std::span<const TracedVolumeChunk> volumeChunks,
                          const FoliageSubmissions& foliage)
  {
    const std::span<RenderObject* const> renderObjects = objects.objects;

    assert(objects.instanceMasks.size() == renderObjects.size());
    assert(objects.alphaCutoffs.size() == renderObjects.size());

    m_objectAlphaCutoffs = objects.alphaCutoffs;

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

    buildAccelerationStructures(renderInfo, objects, cloud, volumeChunks, tracesFoliage);

    recordTraceInputBarrier(renderInfo);

    updateCloudUniform(renderInfo->currentFrame, cloud);

    // Before any view binds the set: a set is not rewritten once it was bound in the command buffer being recorded
    updateRTDescriptorSet(renderInfo->currentFrame);

    return true;
  }

  void RayTracer::buildAccelerationStructures(const RenderInfo* renderInfo,
                                              const TracedObjects& objects,
                                              const std::shared_ptr<Cloud>& cloud,
                                              const std::span<const TracedVolumeChunk> volumeChunks,
                                              const bool tracesFoliage)
  {
    auto& frame = m_frameResources[renderInfo->currentFrame];

    // The static shadow BLAS, when it is rebuilt, and the frame's TLAS
    const GpuProfileScope accelerationStructureScope(*renderInfo->commandBuffer, "Acceleration structures");

    const std::span<RenderObject* const> renderObjects = objects.objects;
    const std::span<const uint32_t> objectInstanceMasks = objects.instanceMasks;

    compareTracedObjects(objects);

    updateMeshInfos(frame, renderObjects);

    updateVolumeChunkInfos(frame, volumeChunks);

    updateFoliageGeometryInfos(frame, tracesFoliage, renderInfo->currentFrame);

    updateStaticShadows(renderInfo, renderObjects, objectInstanceMasks);

    buildTLAS(renderInfo, renderObjects, objectInstanceMasks, cloud, volumeChunks, tracesFoliage);
  }

  auto RayTracer::parallelInstances() const
  {
    return [pool = m_jobPool.lock()](const uint32_t count, auto&& body) {
      parallelRanges(pool.get(), count, s_instanceGrain, body);
    };
  }

  void RayTracer::compareTracedObjects(const TracedObjects& objects)
  {
    const auto count = static_cast<uint32_t>(objects.objects.size());

    m_traced.beginFrame(count);

    if (std::exchange(m_instanceBitsMoved, false))
    {
      m_traced.changeCasters();
      m_traced.changeInstances();
    }

    const uint64_t geometry = Model::getBufferReplacements();

    // A model's new buffers leave its objects as they were, so every object counts as changed
    const bool moved = m_traced.hasGeometryMoved(geometry);
    const TracedChanges::Changes changes {
      .version = objects.version,
      .geometry = geometry,
      .whole = objects.whole,
      .changed = objects.changed,
      .scrolled = objects.scrolled
    };

    m_traced.compare(changes, parallelInstances(), [&](const uint32_t i) {
      const RenderObject& object = *objects.objects[i];

      return TracedChanges::Input {
        .object = &object,
        .state = { object.getRevision(), objects.instanceMasks[i], objects.alphaCutoffs[i] },
        .texture = object.getTexture().get(),
        .specularMap = object.getSpecularMap().get(),
        // A scrolling texture moves every frame
        .scrolls = object.getTextureScroll() != glm::vec2(0.0f),
        .always = moved
      };
    });

    if (m_traced.assignTextureSlots(m_textureSlots, m_tracedTextures))
    {
      warnTextureOverflow();
    }

    refreshTextureImageInfos();
  }

  void RayTracer::refreshTextureImageInfos()
  {
    m_textureImageInfos.clear();

    for (const void* texture : m_tracedTextures)
    {
      m_textureImageInfos.push_back(static_cast<const Texture*>(texture)->getImageInfo());
    }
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

  void RayTracer::recordTraceInputBarrier(const RenderInfo* renderInfo)
  {
    // Host writes (instances, mesh infos) are made visible to the device by the queue submission itself, and the models'
    // and chunks' buffers by the barriers recorded after their uploads. The traces run in the ray tracing pipeline or,
    // for ray query shading, in compute; the traced fog's shadow queries run in compute too.
    constexpr vk::MemoryBarrier2 memoryBarrier {
      .srcStageMask = vk::PipelineStageFlagBits2::eAccelerationStructureBuildKHR,
      .srcAccessMask = vk::AccessFlagBits2::eAccelerationStructureWriteKHR,
      .dstStageMask = vk::PipelineStageFlagBits2::eRayTracingShaderKHR | vk::PipelineStageFlagBits2::eComputeShader,
      .dstAccessMask = vk::AccessFlagBits2::eAccelerationStructureReadKHR
    };

    renderInfo->commandBuffer->pipelineBarrier({ .memoryBarrierCount = 1, .pMemoryBarriers = &memoryBarrier });
  }

  void RayTracer::buildTLAS(const RenderInfo* renderInfo,
                            std::span<RenderObject* const> renderObjects,
                            const std::span<const uint32_t> objectInstanceMasks,
                            const std::shared_ptr<Cloud>& cloud,
                            const std::span<const TracedVolumeChunk> volumeChunks,
                            const bool tracesFoliage)
  {
    auto& frame = m_frameResources[renderInfo->currentFrame];

    const auto instanceCount = static_cast<uint32_t>(renderObjects.size() + volumeChunks.size() + (cloud ? 1 : 0) +
                                                     (tracesFoliage ? 1 : 0) + (*m_staticShadowBlas ? 1 : 0));

    reserveTLAS(frame, instanceCount);

    if (std::exchange(m_mergedCastersMoved, false))
    {
      m_traced.changeInstances();
    }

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
    frame.instancesWrittenAt = 0;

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
                                    std::span<RenderObject* const> renderObjects,
                                    const std::span<const uint32_t> objectInstanceMasks,
                                    const std::shared_ptr<Cloud>& cloud,
                                    const std::span<const TracedVolumeChunk> volumeChunks,
                                    const bool tracesFoliage,
                                    const uint32_t currentFrame)
  {
    // Rays are not forced opaque, so that foliage can run its any hit shader; every other instance is opaque itself
    constexpr vk::GeometryInstanceFlagsKHR opaque = vk::GeometryInstanceFlagBitsKHR::eForceOpaque;

    populateObjectInstances(m_frameResources[currentFrame], renderObjects, objectInstanceMasks);

    auto instanceIndex = static_cast<uint32_t>(renderObjects.size());

    // Volume surfaces are double-sided, so their triangles are not culled by facing; their custom index is the chunk's
    // entry in the volume chunk table.
    uint32_t chunkIndex = 0;

    for (const TracedVolumeChunk& chunk : volumeChunks)
    {
      instances[instanceIndex] = makeInstance(chunk.modelMatrix, chunk.mesh->getBLASAddress(), chunkIndex, 2,
                                              chunk.instanceMask,
                                              vk::GeometryInstanceFlagBitsKHR::eTriangleFacingCullDisable | opaque);

      ++instanceIndex;
      ++chunkIndex;
    }

    if (cloud)
    {
      const glm::mat4 modelMatrix = glm::scale(glm::translate(glm::mat4(1.0f), cloud->getTranslation()), cloud->getScale());

      // No shadow ray meets the cloud: the receivers march its density instead (rayTracing/CloudShadow.glsl)
      instances[instanceIndex] = makeInstance(modelMatrix, cloud->getBLAS(), instanceIndex, 1, m_instanceBits.views,
                                              opaque);

      ++instanceIndex;
    }

    // Foliage vertices are already in world space. Its leaves are seen from both sides by every view, and it casts no
    // traced shadows, as it casts no shadow maps in raster.
    if (tracesFoliage)
    {
      instances[instanceIndex] = makeInstance(glm::mat4(1.0f), m_foliageTracer->getBLAS(currentFrame), 0, 3,
                                              m_instanceBits.views,
                                              vk::GeometryInstanceFlagBitsKHR::eTriangleFacingCullDisable);

      ++instanceIndex;
    }

    // Already in world space, and only casters that shadow every light. No view's rays carry its mask bits, so nothing
    // reads a hit on it.
    if (*m_staticShadowBlas)
    {
      instances[instanceIndex] = makeInstance(glm::mat4(1.0f), *m_staticShadowBlas, 0, 0, m_instanceBits.lights,
                                              opaque);
    }
  }

  void RayTracer::populateObjectInstances(FrameResources& frame,
                                          std::span<RenderObject* const> renderObjects,
                                          const std::span<const uint32_t> objectInstanceMasks)
  {
    auto* instances = static_cast<vk::AccelerationStructureInstanceKHR*>(frame.instances.data);

    // Each instance is written from its own object alone, into memory nothing reads back
    m_traced.forEachInstanceBehind(frame.instancesWrittenAt, parallelInstances(), [&](const uint32_t i) {
      instances[i] = makeObjectInstance(*renderObjects[i], i, objectInstanceMasks[i]);
    });

    frame.instancesWrittenAt = m_traced.getFrame();
  }

  vk::AccelerationStructureInstanceKHR RayTracer::makeObjectInstance(const RenderObject& renderObject,
                                                                     const uint32_t objectIndex,
                                                                     const uint32_t instanceMask) const
  {
    // A merged caster casts its shadows from the static shadow BLAS instead
    const uint32_t mask = isStaticShadowCaster(objectIndex) ? instanceMask & ~m_instanceBits.lights : instanceMask;

    // Only a cut-out object's hits are candidates, which the any hit shader and the ray queries test against its
    // alpha. Both faces of a two-sided object are hit by the rays that cull back faces.
    vk::GeometryInstanceFlagsKHR flags = m_objectAlphaCutoffs[objectIndex] > 0.0f
      ? vk::GeometryInstanceFlagBitsKHR::eForceNoOpaque
      : vk::GeometryInstanceFlagBitsKHR::eForceOpaque;

    if (renderObject.isTwoSided())
    {
      flags |= vk::GeometryInstanceFlagBitsKHR::eTriangleFacingCullDisable;
    }

    return makeInstance(renderObject.getModelMatrix(), renderObject.getModel()->getBLASAddress(), objectIndex, 0, mask,
                        flags);
  }

  void RayTracer::setStaticShadowCasterMerging(const bool merges)
  {
    m_mergesStaticShadows = merges;
    m_staticShadowRetry = s_newStaticShadowRetry;

    if (!merges)
    {
      // Between frames, so the last one may have traced it
      m_logicalDevice->retire(takeStaticShadowBLAS());
      resetStaticShadowSet();
    }
  }

  void RayTracer::beginFrame()
  {
    m_staticShadowBuilds.beginFrame();
  }

  void RayTracer::submitted()
  {
    m_staticShadowBuilds.submit();
  }

  void RayTracer::resetStaticShadowSet()
  {
    m_staticShadowSet = {};
    m_shadowSetUpdatedAt = 0;
    m_shadowCasters.clear();
    m_changedShadowCasters.clear();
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
    m_mergedCastersMoved = true;

    return taken;
  }

  void RayTracer::updateStaticShadows(const RenderInfo* renderInfo,
                                      std::span<RenderObject* const> renderObjects,
                                      const std::span<const uint32_t> objectInstanceMasks)
  {
    if (!mergesStaticShadowsNow())
    {
      return;
    }

    const bool changed = updateStaticShadowSet(renderObjects, objectInstanceMasks);

    // Also when the last build never ran
    if (changed || m_staticShadowBuilds.getLosses() != m_staticShadowLosses)
    {
      m_mergedCastersMoved = true;
      rebuildStaticShadows(renderInfo, renderObjects);
    }
  }

  bool RayTracer::updateStaticShadowSet(std::span<RenderObject* const> renderObjects,
                                        const std::span<const uint32_t> objectInstanceMasks)
  {
    // Since the set's last update rather than the last frame: none is made while merging is off or waits for memory
    const uint64_t updatedAt = m_shadowSetUpdatedAt;

    if (m_traced.isListChangedSince(updatedAt))
    {
      m_shadowCasters.clear();

      for (size_t i = 0; i < renderObjects.size(); ++i)
      {
        m_shadowCasters.push_back(makeShadowCaster(*renderObjects[i], objectInstanceMasks[i], m_objectAlphaCutoffs[i]));
      }

      const bool changed = m_staticShadowSet.update(m_shadowCasters);
      // Only now, so that an update that threw is given every caster again
      m_shadowSetUpdatedAt = m_traced.getFrame();

      return changed;
    }

    m_changedShadowCasters.clear();

    for (const uint32_t i : m_traced.collectCastersChangedSince(updatedAt))
    {
      m_changedShadowCasters.push_back({
        .index = i,
        .caster = makeShadowCaster(*renderObjects[i], objectInstanceMasks[i], m_objectAlphaCutoffs[i])
      });
    }

    m_shadowSetUpdatedAt = m_traced.getFrame();

    return m_staticShadowSet.updateChanged(m_changedShadowCasters);
  }

  StaticShadowSet::Caster RayTracer::makeShadowCaster(RenderObject& renderObject,
                                                      const uint32_t instanceMask,
                                                      const float alphaCutoff) const
  {
    return {
      .object = &renderObject,
      .lifetime = renderObject.weak_from_this(),
      .model = renderObject.getModel().get(),
      .matrix = renderObject.getModelMatrix(),
      .triangleCount = renderObject.getModel()->getTracedTriangleCount(),
      .castsShadows = (instanceMask & s_shadowCasterInstanceMask) != 0,
      .alphaCutout = alphaCutoff > 0.0f,
      // The merged BLAS is one instance, with every light class's bit
      .shadowsEveryLight = (instanceMask & m_instanceBits.lights) == m_instanceBits.lights,
      // A rig moves with its pose, and merging it would only have the BLAS rebuilt
      .staysApart = renderObject.isRigPart()
    };
  }

  void RayTracer::rebuildStaticShadows(const RenderInfo* renderInfo,
                                       std::span<RenderObject* const> renderObjects)
  {
    const GpuProfileScope scope(*renderInfo->commandBuffer, "Static shadow BLAS");

    m_staticShadowBytes = 0;
    m_staticShadowBuilds.record();
    m_staticShadowLosses = m_staticShadowBuilds.getLosses();

    try
    {
      buildStaticShadowBLAS(renderInfo, renderObjects);
    }
    catch (const vk::SystemError& error)
    {
      if (!isOutOfMemory(error))
      {
        resetStaticShadowSet();
        throw;
      }

      stopMergingForMemory(error.what());
    }
    catch (...)
    {
      // Nothing was built, so nothing is merged
      resetStaticShadowSet();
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
    resetStaticShadowSet();
    m_staticShadowRetry.fail(m_staticShadowBytes);

    if (!m_warnedStaticShadowMemory)
    {
      m_warnedStaticShadowMemory = true;
      std::cerr << "Still shadow casters are not merged while memory is short (" << error << ")" << std::endl;
    }
  }

  void RayTracer::buildStaticShadowBLAS(const RenderInfo* renderInfo,
                                        std::span<RenderObject* const> renderObjects)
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
                                                std::span<RenderObject* const> renderObjects)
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
      const uint32_t triangleCount = model->getTracedTriangleCount();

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

    return makeInstance(modelMatrix,
                        m_logicalDevice->getAccelerationStructureDeviceAddress(&accelerationStructureDeviceAddressInfo),
                        customIndex, hitGroupOffset, mask, flags);
  }

  vk::AccelerationStructureInstanceKHR RayTracer::makeInstance(const glm::mat4& modelMatrix,
                                                               const vk::DeviceAddress blasAddress,
                                                               const uint32_t customIndex,
                                                               const uint32_t hitGroupOffset,
                                                               const uint32_t mask,
                                                               const vk::GeometryInstanceFlagsKHR flags)
  {
    // Returned by value: assigning a braced list into the mapped element is ambiguous on GCC.
    return {
      .transform = toTransformMatrix(modelMatrix),
      .instanceCustomIndex = customIndex,
      .mask = mask,
      .instanceShaderBindingTableRecordOffset = hitGroupOffset,
      .flags = static_cast<VkGeometryInstanceFlagsKHR>(flags),
      .accelerationStructureReference = blasAddress
    };
  }

  void RayTracer::updateMeshInfos(FrameResources& frame,
                                  std::span<RenderObject* const> renderObjects)
  {
    // The descriptor needs a buffer even when only a cloud is traced.
    const size_t meshCount = std::max<size_t>(renderObjects.size(), 1);

    if (meshCount * sizeof(MeshInfo) > frame.meshInfos.size)
    {
      frame.meshInfosWrittenAt = 0;
      reserveMappedBuffer(frame.meshInfos, growCapacity(meshCount) * sizeof(MeshInfo), vk::BufferUsageFlagBits::eStorageBuffer);
      frame.meshInfoInfo.buffer = *frame.meshInfos.buffer;
    }

    auto* meshInfos = static_cast<MeshInfo*>(frame.meshInfos.data);

    if (renderObjects.empty())
    {
      // An object that takes index 0 again is new to TracedChanges, so it is written over this
      meshInfos[0] = MeshInfo{};
    }

    m_traced.forEachMeshBehind(frame.meshInfosWrittenAt, [&](const uint32_t i) {
      meshInfos[i] = makeMeshInfo(*renderObjects[i], i);
    });

    frame.meshInfosWrittenAt = m_traced.getFrame();
  }

  MeshInfo RayTracer::makeMeshInfo(const RenderObject& renderObject,
                                   const uint32_t objectIndex) const
  {
    const auto& model = renderObject.getModel();
    const TracedChanges::Slots slots = m_traced.getTextureSlots(objectIndex);

    return {
      .textureTransform = renderObject.getTextureTransform(),
      .vertexAddress = model->getVertexBufferAddress(),
      .indexAddress = model->getIndexBufferAddress(),
      .textureIndex = slots.texture,
      .specularIndex = slots.specularMap,
      .reflectivity = renderObject.getReflectivity(),
      .refractivity = renderObject.getRefractivity(),
      .indexOfRefraction = renderObject.getIndexOfRefraction(),
      .flags = renderObject.isTwoSided() ? s_meshTwoSidedFlag : 0u,
      .alphaCutoff = m_objectAlphaCutoffs[objectIndex]
    };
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

    if (assignment.overflowed)
    {
      warnTextureOverflow();
    }

    return assignment.slot;
  }

  void RayTracer::warnTextureOverflow()
  {
    if (!m_warnedTextureOverflow)
    {
      m_warnedTextureOverflow = true;
      std::cerr << "More than " << m_textureSlots.capacity()
                << " distinct textures traced in a frame; the extra ones show the first texture" << std::endl;
    }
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

    m_descriptorWrites[2] = write(5, vk::DescriptorType::eStorageBuffer);
    m_descriptorWrites[2].pBufferInfo = &frameResources.meshInfoInfo;

    m_descriptorWrites[3] = m_cloudUniform->getDescriptorSet(6, descriptorSet, currentFrame);

    m_descriptorWrites[4] = write(8, vk::DescriptorType::eStorageBuffer);
    m_descriptorWrites[4].pBufferInfo = &frameResources.volumeChunkInfoInfo;

    m_descriptorWrites[5] = write(10, vk::DescriptorType::eStorageBuffer);
    m_descriptorWrites[5].pBufferInfo = &frameResources.foliageGeometryInfoInfo;

    m_descriptorWrites[6] = m_skyUniform->getDescriptorSet(7, descriptorSet, currentFrame);

    uint32_t count = 7;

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
