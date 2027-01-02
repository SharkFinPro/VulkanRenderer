# Components - UI and rendering components
set(VULKAN_ENGINE_SOURCES_COMPONENTS
  # Asset Manager
    # Derived data cache
    components/assets/cache/CacheDirectory.cpp
    components/assets/cache/CacheDirectory.h
    components/assets/cache/CacheFile.cpp
    components/assets/cache/CacheFile.h
    components/assets/cache/DerivedDataCache.cpp
    components/assets/cache/DerivedDataCache.h
    components/assets/cache/LittleEndian.h
    components/assets/cache/RegularFile.cpp
    components/assets/cache/RegularFile.h

    # Fonts
    components/assets/fonts/Font.cpp
    components/assets/fonts/Font.h
    components/assets/fonts/GlyphAtlasLayout.h
    components/assets/fonts/Utf8.cpp
    components/assets/fonts/Utf8.h

    # Objects - Renderable objects and data structures
    components/assets/objects/Cloud.cpp
    components/assets/objects/Cloud.h
    components/assets/objects/Material.cpp
    components/assets/objects/Material.h
    components/assets/objects/Mesh.cpp
    components/assets/objects/Mesh.h
    components/assets/objects/Model.cpp
    components/assets/objects/Model.h
    components/assets/objects/ModelBuffers.cpp
    components/assets/objects/ModelBuffers.h
    components/assets/objects/ModelFile.cpp
    components/assets/objects/ModelFile.h
    components/assets/objects/ModelImport.cpp
    components/assets/objects/ModelImport.h
    components/assets/objects/ModelIOSystem.cpp
    components/assets/objects/ModelIOSystem.h
    components/assets/objects/ModelLevels.cpp
    components/assets/objects/ModelLevels.h
    components/assets/objects/ModelLod.cpp
    components/assets/objects/ModelLod.h
    components/assets/objects/ModelLodBuilder.cpp
    components/assets/objects/ModelLodBuilder.h
    components/assets/objects/ModelLodCache.cpp
    components/assets/objects/ModelLodCache.h
    components/assets/objects/ModelReference.cpp
    components/assets/objects/ModelReference.h
    components/assets/objects/ModelSource.cpp
    components/assets/objects/ModelSource.h
    components/assets/objects/ModelStreamer.cpp
    components/assets/objects/ModelStreamer.h
    components/assets/objects/ModelStreaming.h
    components/assets/objects/PackedModelCache.cpp
    components/assets/objects/PackedModelCache.h
    components/assets/objects/RenderObject.cpp
    components/assets/objects/RenderObject.h
    components/assets/objects/RigBones.h
    components/assets/objects/RigClipReader.cpp
    components/assets/objects/RigClipReader.h
    components/assets/objects/RigDefects.cpp
    components/assets/objects/RigDefects.h
    components/assets/objects/RiggedModelFile.cpp
    components/assets/objects/RiggedModelFile.h
    components/assets/objects/RiggedModel.cpp
    components/assets/objects/RiggedModel.h
    components/assets/objects/RiggedObject.cpp
    components/assets/objects/RiggedObject.h
    components/assets/objects/RigMatrix.h
    components/assets/objects/RigPose.cpp
    components/assets/objects/RigPose.h
    components/assets/objects/RigShapeReader.cpp
    components/assets/objects/RigShapeReader.h
    components/assets/objects/RigShapes.cpp
    components/assets/objects/RigShapes.h
    components/assets/objects/RigSkin.cpp
    components/assets/objects/RigSkin.h
    components/assets/objects/RigSkinReader.cpp
    components/assets/objects/RigSkinReader.h
    components/assets/objects/RigSmoothing.cpp
    components/assets/objects/RigSmoothing.h
    components/assets/objects/SkinGeometry.cpp
    components/assets/objects/SkinGeometry.h
    components/assets/objects/SkinLevels.cpp
    components/assets/objects/SkinLevels.h
    components/assets/objects/VertexSnap.cpp
    components/assets/objects/VertexSnap.h

    # Particle Systems
    components/assets/particleSystems/ParticleBounds.cpp
    components/assets/particleSystems/ParticleBounds.h
    components/assets/particleSystems/ParticleEmitterClock.cpp
    components/assets/particleSystems/ParticleEmitterClock.h
    components/assets/particleSystems/ParticleEmitterDescription.cpp
    components/assets/particleSystems/ParticleEmitterDescription.h
    components/assets/particleSystems/ParticleExclusion.cpp
    components/assets/particleSystems/ParticleExclusion.h
    components/assets/particleSystems/ParticleMotion.cpp
    components/assets/particleSystems/ParticleMotion.h
    components/assets/particleSystems/ParticleParams.cpp
    components/assets/particleSystems/ParticleParams.h
    components/assets/particleSystems/ParticleSort.cpp
    components/assets/particleSystems/ParticleSort.h
    components/assets/particleSystems/ParticleSystem.cpp
    components/assets/particleSystems/ParticleSystem.h
    components/assets/particleSystems/ParticleSystemSubmission.h
    components/assets/particleSystems/SmokeCapacity.h
    components/assets/particleSystems/SmokeSystem.cpp
    components/assets/particleSystems/SmokeSystem.h

    # Residency
    components/assets/residency/PendingAssets.h
    components/assets/residency/ResidencyManager.cpp
    components/assets/residency/ResidencyManager.h
    components/assets/residency/ResidencyPlanner.cpp
    components/assets/residency/ResidencyPlanner.h
    components/assets/residency/ResidencyPolicy.h
    components/assets/residency/ResidencyStatistics.h
    components/assets/residency/TextureResidencyManager.h

    # Textures
    components/assets/textures/BlockCompression.cpp
    components/assets/textures/BlockCompression.h
    components/assets/textures/ImageFile.cpp
    components/assets/textures/ImageFile.h
    components/assets/textures/MipCache.cpp
    components/assets/textures/MipCache.h
    components/assets/textures/MipChain.cpp
    components/assets/textures/MipChain.h
    components/assets/textures/MipFormat.h
    components/assets/textures/MipStreaming.h
    components/assets/textures/MipVulkanFormat.h
    components/assets/textures/Texture.cpp
    components/assets/textures/Texture.h
    components/assets/textures/Texture2D.cpp
    components/assets/textures/Texture2D.h
    components/assets/textures/Texture2DArray.cpp
    components/assets/textures/Texture2DArray.h
    components/assets/textures/Texture3D.cpp
    components/assets/textures/Texture3D.h
    components/assets/textures/Texture3DSize.h
    components/assets/textures/TextureCompression.h
    components/assets/textures/TextureCubemap.cpp
    components/assets/textures/TextureCubemap.h
    components/assets/textures/TextureGlyph.cpp
    components/assets/textures/TextureGlyph.h
    components/assets/textures/TextureStreamer.cpp
    components/assets/textures/TextureStreamer.h

    # Volume surfaces
    components/assets/volume/MarchingCubesExtractor.cpp
    components/assets/volume/MarchingCubesExtractor.h
    components/assets/volume/MarchingCubesTables.h
    components/assets/volume/SurfaceExtractor.h
    components/assets/volume/VolumeChunking.cpp
    components/assets/volume/VolumeChunking.h
    components/assets/volume/VolumeLoading.h
    components/assets/volume/VolumeMaterial.h
    components/assets/volume/VolumePalette.cpp
    components/assets/volume/VolumePalette.h
    components/assets/volume/VolumeScheduler.h
    components/assets/volume/VolumeSource.h
    components/assets/volume/VolumeSurface.cpp
    components/assets/volume/VolumeSurface.h
    components/assets/volume/VolumeVertex.h

  components/assets/AssetManager.cpp
  components/assets/AssetManager.h

  # Camera
  components/camera/Camera.cpp
  components/camera/Camera.h
  components/camera/CameraKeyMap.h

  # Command Buffer Management
  components/commandBuffer/CommandBuffer.cpp
  components/commandBuffer/CommandBuffer.h
  components/commandBuffer/DrawTriangles.h
  components/commandBuffer/SecondaryCommandBuffer.cpp
  components/commandBuffer/SecondaryCommandBuffer.h
  components/commandBuffer/SingleUseCommandBuffer.cpp
  components/commandBuffer/SingleUseCommandBuffer.h

  # Computing
  components/computingManager/ComputingManager.cpp
  components/computingManager/ComputingManager.h

  # ImGui
  components/imGui/ImGuiInstance.cpp
  components/imGui/ImGuiInstance.h

  # Instance Management
  components/instance/DebugMessenger.cpp
  components/instance/DebugMessenger.h
  components/instance/Instance.cpp
  components/instance/Instance.h

  # Lighting
    # Lights
    components/lighting/lights/DirectionalLight.cpp
    components/lighting/lights/DirectionalLight.h
    components/lighting/lights/DirectionalShadow.h
    components/lighting/lights/Light.cpp
    components/lighting/lights/Light.h
    components/lighting/lights/LightCull.h
    components/lighting/lights/LightHierarchy.h
    components/lighting/lights/LightRange.h
    components/lighting/lights/LightSelection.h
    components/lighting/lights/LightTiles.h
    components/lighting/lights/LightUniforms.h
    components/lighting/lights/LightUnits.h
    components/lighting/lights/LightValues.h
    components/lighting/lights/PointLight.cpp
    components/lighting/lights/PointLight.h
    components/lighting/lights/ShadowBias.h
    components/lighting/lights/ShadowFade.h
    components/lighting/lights/ShadowFilter.h
    components/lighting/lights/ShadowImpact.h
    components/lighting/lights/ShadowMapLimits.h
    components/lighting/lights/ShadowQuality.h
    components/lighting/lights/SpotLight.cpp
    components/lighting/lights/SpotLight.h

  components/lighting/LightingDetail.h
  components/lighting/LightTileBuffers.cpp
  components/lighting/LightTileBuffers.h
  components/lighting/LightingManager.cpp
  components/lighting/LightingManager.h
  components/lighting/ShadowMapPool.cpp
  components/lighting/ShadowMapPool.h

  # Logical Device Management
  components/logicalDevice/DeferredDestructionQueue.cpp
  components/logicalDevice/DeferredDestructionQueue.h
  components/logicalDevice/DeviceObject.cpp
  components/logicalDevice/DeviceObject.h
  components/logicalDevice/DeviceMemoryAllocator.cpp
  components/logicalDevice/DeviceMemoryAllocator.h
  components/logicalDevice/MemoryBudget.h
  components/logicalDevice/MemoryReclaimer.h
  components/logicalDevice/MemoryRecovery.h
  components/logicalDevice/MemoryRetry.h
  components/logicalDevice/MemoryShortage.cpp
  components/logicalDevice/MemoryShortage.h
  components/logicalDevice/MemorySuballocator.cpp
  components/logicalDevice/MemorySuballocator.h
  components/logicalDevice/PooledMemory.cpp
  components/logicalDevice/PooledMemory.h
  components/logicalDevice/LogicalDevice.cpp
  components/logicalDevice/LogicalDevice.h
  components/logicalDevice/ResourceKind.h

  # Physical Device Management
  components/physicalDevice/DeviceRanking.cpp
  components/physicalDevice/DeviceRanking.h
  components/physicalDevice/GpuCapabilities.h
  components/physicalDevice/PhysicalDevice.cpp
  components/physicalDevice/PhysicalDevice.h
  components/physicalDevice/RayRecursion.h

  # Profiling - frame timings and statistics
  components/profiler/FrameStatistics.h
  components/profiler/Profiler.cpp
  components/profiler/Profiler.h

  # Rendering Manager
    # Renderer2D
    components/renderingManager/renderer2D/Draw2DRuns.h
    components/renderingManager/renderer2D/FontSelection.h
    components/renderingManager/renderer2D/Renderer2D.cpp
    components/renderingManager/renderer2D/Renderer2D.h

    # Renderer3D
    components/renderingManager/renderer3D/DebugShapes.cpp
    components/renderingManager/renderer3D/DebugShapes.h
    components/renderingManager/renderer3D/DrawOrder.h
    components/renderingManager/renderer3D/DrawRun.cpp
    components/renderingManager/renderer3D/DrawRun.h
    components/renderingManager/renderer3D/MousePicker.cpp
    components/renderingManager/renderer3D/MousePicker.h
    components/renderingManager/renderer3D/ObjectBatch.cpp
    components/renderingManager/renderer3D/ObjectBatch.h
    components/renderingManager/renderer3D/ObjectFlags.h
    components/renderingManager/renderer3D/ObjectSubmission.h
    components/renderingManager/renderer3D/ObjectTable.cpp
    components/renderingManager/renderer3D/ObjectTable.h
    components/renderingManager/renderer3D/PickList.h
    components/renderingManager/renderer3D/PickRequests.h
    components/renderingManager/renderer3D/PickResult.h
    components/renderingManager/renderer3D/PipelineParameters.h
    components/renderingManager/renderer3D/PushConstantStages.h
    components/renderingManager/renderer3D/RayTracer.cpp
    components/renderingManager/renderer3D/RayTracer.h
    components/renderingManager/renderer3D/RayViewClasses.h
    components/renderingManager/renderer3D/Renderer3D.cpp
    components/renderingManager/renderer3D/Renderer3D.h
    components/renderingManager/renderer3D/SceneMembership.h
    components/renderingManager/renderer3D/SlotChanges.h
    components/renderingManager/renderer3D/SlotDemand.h
    components/renderingManager/renderer3D/SlotLevels.h
    components/renderingManager/renderer3D/KeptShadowLists.h
    components/renderingManager/renderer3D/SlotVisits.h
    components/renderingManager/renderer3D/SlotBlocks.h
    components/renderingManager/renderer3D/SubmittedObjects.cpp
    components/renderingManager/renderer3D/SubmittedObjects.h
    components/renderingManager/renderer3D/StaticShadowSet.h
    components/renderingManager/renderer3D/TracedChanges.h
    components/renderingManager/renderer3D/TracedInputs.h
    components/renderingManager/renderer3D/TracedSummary.h

      # Foliage
      components/renderingManager/renderer3D/foliage/FoliageLayout.h
      components/renderingManager/renderer3D/foliage/FoliageTracer.cpp
      components/renderingManager/renderer3D/foliage/FoliageTracer.h
      components/renderingManager/renderer3D/foliage/Swordfern.h

      # Skinning
      components/renderingManager/renderer3D/skinning/RigVisibility.h
      components/renderingManager/renderer3D/skinning/SkinningPass.cpp
      components/renderingManager/renderer3D/skinning/SkinningPass.h
      components/renderingManager/renderer3D/skinning/SkinTracer.cpp
      components/renderingManager/renderer3D/skinning/SkinTracer.h

  components/renderingManager/Bloom.h
  components/renderingManager/BloomPass.cpp
  components/renderingManager/BloomPass.h
  components/renderingManager/BloomTarget.cpp
  components/renderingManager/BloomTarget.h
  components/renderingManager/Exposure.h
  components/renderingManager/Fog.h
  components/renderingManager/FogTarget.cpp
  components/renderingManager/FogTarget.h
  components/renderingManager/FrameScheduler.cpp
  components/renderingManager/FrameScheduler.h
  components/renderingManager/FrameTimeline.h
  components/renderingManager/ImageAcquisition.h
  components/renderingManager/ImageResource.cpp
  components/renderingManager/ImageResource.h
  components/renderingManager/LevelOfDetail.h
  components/renderingManager/PoseUpdateRate.h
  components/renderingManager/Multisampling.h
  components/renderingManager/PostChain.h
  components/renderingManager/PostProcess.h
  components/renderingManager/RenderingManager.cpp
  components/renderingManager/RenderingManager.h
  components/renderingManager/RenderTarget.cpp
  components/renderingManager/RenderTarget.h
  components/renderingManager/RenderTargetFormats.h
  components/renderingManager/RenderTargetLayouts.cpp
  components/renderingManager/RenderTargetLayouts.h
  components/renderingManager/Sky.h
  components/renderingManager/Temporal.h
  components/renderingManager/TemporalTarget.cpp
  components/renderingManager/TemporalTarget.h
  components/renderingManager/AttachmentImages.cpp
  components/renderingManager/AttachmentImages.h
  components/renderingManager/Deferred.h
  components/renderingManager/GBuffer.h
  components/renderingManager/GBufferTarget.cpp
  components/renderingManager/GBufferTarget.h
  components/renderingManager/Velocity.h
  components/renderingManager/VelocityTarget.cpp
  components/renderingManager/VelocityTarget.h
  components/renderingManager/View.cpp
  components/renderingManager/View.h
  components/renderingManager/ViewMask.h
  components/renderingManager/ViewRecording.h
  components/renderingManager/ViewRules.h
  components/renderingManager/RenderResolution.h

  # Upload Queue
  components/uploadQueue/UploadQueue.cpp
  components/uploadQueue/UploadQueue.h
  components/uploadQueue/UploadRecorder.cpp
  components/uploadQueue/UploadRecorder.h
  components/uploadQueue/UploadRequest.cpp
  components/uploadQueue/UploadRequest.h

  # Windows
  components/window/PresentMode.cpp
  components/window/PresentMode.h
  components/window/Surface.cpp
  components/window/Surface.h
  components/window/SurfaceFormat.cpp
  components/window/SurfaceFormat.h
  components/window/SwapChain.cpp
  components/window/SwapChain.h
  components/window/TitleBar.cpp
  components/window/TitleBar.h
  components/window/Window.cpp
  components/window/Window.h
  components/window/WindowPlacement.cpp
  components/window/WindowPlacement.h

    # Custom decoration backends: the shared base here, one window system each below
    components/window/chrome/WindowChrome.cpp
    components/window/chrome/WindowChrome.h

    # Event processing: the shared base here, the Windows implementation below
    components/window/eventPump/EventPump.cpp
    components/window/eventPump/EventPump.h
)

if(WIN32)
  list(APPEND VULKAN_ENGINE_SOURCES_COMPONENTS
    components/window/chrome/Win32WindowChrome.cpp
    components/window/eventPump/Win32EventPump.cpp
    components/window/eventPump/Win32ResumableCall.cpp
    components/window/eventPump/Win32ResumableCall.h
  )
elseif(APPLE)
  list(APPEND VULKAN_ENGINE_SOURCES_COMPONENTS components/window/chrome/CocoaWindowChrome.mm)
else()
  list(APPEND VULKAN_ENGINE_SOURCES_COMPONENTS components/window/chrome/X11WindowChrome.cpp)
endif()

# Pipeline Infrastructure
set(VULKAN_ENGINE_SOURCES_PIPELINES
  components/pipelines/ComputePipeline.cpp
  components/pipelines/ComputePipeline.h
  components/pipelines/GraphicsPipeline.cpp
  components/pipelines/GraphicsPipeline.h
  components/pipelines/LightingSpecialization.h
  components/pipelines/Pipeline.cpp
  components/pipelines/Pipeline.h
  components/pipelines/RayTracingPipeline.cpp
  components/pipelines/RayTracingPipeline.h

  # Descriptor Sets
  components/pipelines/descriptorSets/DescriptorAllocator.cpp
  components/pipelines/descriptorSets/DescriptorAllocator.h
  components/pipelines/descriptorSets/DescriptorSet.cpp
  components/pipelines/descriptorSets/DescriptorSet.h

  # Pipeline Management
  components/pipelines/pipelineManager/PipelineManager.cpp
  components/pipelines/pipelineManager/PipelineManager.h

  # Shader Modules
  components/pipelines/shaderModules/ShaderModule.cpp
  components/pipelines/shaderModules/ShaderModule.h

  # Uniform and storage buffers
  components/pipelines/uniformBuffers/MappedStorageBuffer.cpp
  components/pipelines/uniformBuffers/MappedStorageBuffer.h
  components/pipelines/uniformBuffers/UniformBuffer.cpp
  components/pipelines/uniformBuffers/UniformBuffer.h
)

# implementations Pipeline Implementations
set(VULKAN_ENGINE_SOURCES_PIPELINES_IMPLEMENTATIONS
  # Other Pipelines
  components/pipelines/implementations/DotsPipeline.cpp
  components/pipelines/implementations/DotsPipeline.h
  components/pipelines/implementations/ExposurePipeline.cpp
  components/pipelines/implementations/ExposurePipeline.h
  components/pipelines/implementations/FogPipeline.cpp
  components/pipelines/implementations/FogPipeline.h
  components/pipelines/implementations/LightTilePipeline.cpp
  components/pipelines/implementations/LightTilePipeline.h
  components/pipelines/implementations/RayQueryShadingPipeline.cpp
  components/pipelines/implementations/RayQueryShadingPipeline.h
  components/pipelines/implementations/LinePipeline.cpp
  components/pipelines/implementations/LinePipeline.h
  components/pipelines/implementations/ParticlePipeline.cpp
  components/pipelines/implementations/ParticlePipeline.h
  components/pipelines/implementations/ParticleSortPipeline.cpp
  components/pipelines/implementations/ParticleSortPipeline.h
  components/pipelines/implementations/SkinningPipeline.cpp
  components/pipelines/implementations/SkinningPipeline.h
  components/pipelines/implementations/SmokePipeline.cpp
  components/pipelines/implementations/SmokePipeline.h

  # Foliage Pipelines
  components/pipelines/implementations/foliage/FoliageGeneratorPipeline.cpp
  components/pipelines/implementations/foliage/FoliageGeneratorPipeline.h
  components/pipelines/implementations/foliage/FoliagePipeline.cpp
  components/pipelines/implementations/foliage/FoliagePipeline.h
  components/pipelines/implementations/foliage/SwordfernPipeline.cpp
  components/pipelines/implementations/foliage/SwordfernPipeline.h

  # Configuration and State Headers
  components/pipelines/implementations/common/GraphicsPipelineStates.h
  components/pipelines/implementations/common/PipelineTypes.h

  # Vertex Input States
  components/pipelines/implementations/vertexInputs/Instance2D.h
  components/pipelines/implementations/vertexInputs/LineInstance.h
  components/pipelines/implementations/vertexInputs/Particle.h
  components/pipelines/implementations/vertexInputs/SmokeParticle.h
  components/pipelines/implementations/vertexInputs/VolumeVertexInput.h
  components/pipelines/implementations/vertexInputs/Vertex.h
)

# Utilities - Helper functions and common operations
set(VULKAN_ENGINE_SOURCES_UTILITIES
  utilities/BlasRefits.h
  utilities/Bounds.h
  utilities/BufferGrowth.h
  utilities/Buffers.cpp
  utilities/Buffers.h
  utilities/ChangeMarks.h
  utilities/CompletionQueue.h
  utilities/ComputeDispatch.h
  utilities/EventSystem.h
  utilities/FrameLimiter.cpp
  utilities/FrameLimiter.h
  utilities/Frustum.cpp
  utilities/Frustum.h
  utilities/GeometryDemand.h
  utilities/Hash64.h
  utilities/Images.cpp
  utilities/Images.h
  utilities/JobPool.cpp
  utilities/JobPool.h
  utilities/LightingSpace.h
  utilities/LodSelection.h
  utilities/MemoryTypes.h
  utilities/ParallelFor.h
  utilities/ParallelRanges.h
  utilities/RequireArgument.h
  utilities/Revision.h
  utilities/ShutdownRegistry.h
  utilities/TexelBlock.h
  utilities/TextureDemand.h
  utilities/DemandAlerts.h
  utilities/TextureSlots.h
  utilities/TraceFeatures.h
  utilities/TextureScroll.h
  utilities/TimingSpans.h
  utilities/PoseTurns.h
  utilities/SkinHistory.h
  utilities/SubmissionWatch.h
  utilities/TransformHistory.h
  utilities/UploadSchedule.h
  utilities/UvDensity.h
)

# Base Engine Files
set(VULKAN_ENGINE_SOURCES_BASE
  VulkanEngine.cpp
  VulkanEngine.h
  EngineConfig.h
)

# Combine all source groups
set(VULKAN_ENGINE_SOURCES
  ${VULKAN_ENGINE_SOURCES_COMPONENTS}
  ${VULKAN_ENGINE_SOURCES_PIPELINES_IMPLEMENTATIONS}
  ${VULKAN_ENGINE_SOURCES_PIPELINES}
  ${VULKAN_ENGINE_SOURCES_UTILITIES}
  ${VULKAN_ENGINE_SOURCES_BASE}
)

# Validation: Ensure all listed files exist
foreach(SOURCE_FILE ${VULKAN_ENGINE_SOURCES})
  if(NOT EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/${SOURCE_FILE}")
    message(WARNING "Source file not found: ${SOURCE_FILE}")
  endif()
endforeach()