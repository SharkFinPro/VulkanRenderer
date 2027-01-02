#include "Renderer3D.h"
#include "MousePicker.h"
#include "ObjectFlags.h"
#include "ObjectTable.h"
#include "PushConstantStages.h"
#include "Renderer3DPushConstants.h"
#include "components/assets/AssetManager.h"
#include "components/assets/objects/Material.h"
#include "components/assets/objects/Model.h"
#include "components/assets/objects/ModelLod.h"
#include "components/assets/objects/RenderObject.h"
#include "components/assets/objects/RiggedObject.h"
#include "components/assets/objects/Mesh.h"
#include "components/assets/particleSystems/ParticleSystem.h"
#include "components/assets/particleSystems/SmokeSystem.h"
#include "components/assets/volume/VolumePalette.h"
#include "components/assets/volume/VolumeSurface.h"
#include "components/assets/textures/Texture3D.h"
#include "components/assets/textures/TextureCubemap.h"
#include "components/commandBuffer/CommandBuffer.h"
#include "components/lighting/LightingManager.h"
#include "components/lighting/lights/Light.h"
#include "components/lighting/lights/PointLight.h"
#include "components/lighting/lights/ShadowBias.h"
#include "components/lighting/lights/ShadowQuality.h"
#include "components/lighting/lights/DirectionalLight.h"
#include "components/lighting/lights/SpotLight.h"
#include "components/logicalDevice/LogicalDevice.h"
#include "components/physicalDevice/PhysicalDevice.h"
#include "components/pipelines/descriptorSets/DescriptorSet.h"
#include "components/pipelines/implementations/LinePipeline.h"
#include "components/pipelines/implementations/common/PipelineTypes.h"
#include "components/pipelines/pipelineManager/PipelineManager.h"
#include "components/pipelines/uniformBuffers/UniformBuffer.h"
#include "components/profiler/Profiler.h"
#include "components/renderingManager/Deferred.h"
#include "components/renderingManager/Sky.h"
#include "components/renderingManager/ViewMask.h"
#include "components/renderingManager/ViewRules.h"
#include "utilities/Frustum.h"
#include "utilities/ParallelRanges.h"
#include "utilities/RequireArgument.h"
#include "utilities/TextureDemand.h"
#include "utilities/TransformHistory.h"
#include <glm/gtc/matrix_transform.hpp>
#include <glm/matrix.hpp>
#include <algorithm>
#include <array>
#include <cassert>
#include <cmath>
#include <iostream>
#include <iterator>
#include <limits>
#include <numeric>
#include <optional>
#include <span>
#include <stdexcept>
#include <type_traits>
#include <utility>

namespace {

  // Every level a model can have fits in where it is kept
  static_assert(vke::s_maxModelLods < (1u << vke::s_drawLevelBits));
  static_assert(vke::s_maxModelLods <= std::numeric_limits<decltype(vke::LodState::level)>::max());

  // The pipelines whose fragment shaders light the object, which take the lighting set at set 2
  [[nodiscard]] bool usesLightingSet(const vke::PipelineType pipelineType)
  {
    switch (pipelineType)
    {
      case vke::PipelineType::bumpyCurtain:
      case vke::PipelineType::crosses:
      case vke::PipelineType::curtain:
      case vke::PipelineType::ellipticalDots:
      case vke::PipelineType::noisyEllipticalDots:
      case vke::PipelineType::object:
      case vke::PipelineType::snake:
        return true;
      default:
        return false;
    }
  }

  // The lit pipelines whose fragments read their lights from the view's light tiles. The crosses shade in object space,
  // which the tiles of the pixels they cover do not hold, so they test every light (common/LightWalk.glsl).
  [[nodiscard]] bool readsLightTiles(const vke::PipelineType pipelineType)
  {
    return usesLightingSet(pipelineType) && pipelineType != vke::PipelineType::crosses;
  }

  // The pipelines whose vertex stage places every vertex by the model matrix alone, so the model's bounds under that
  // matrix enclose everything they draw and the main pass can cull them against the camera. Others displace vertices
  // (curtains, snake) or emit geometry from a geometry stage (crosses, snake), which can reach past the bounds; a pipeline
  // not listed here is never culled.
  [[nodiscard]] bool cullsByBounds(const vke::PipelineType pipelineType)
  {
    switch (pipelineType)
    {
      case vke::PipelineType::cubeMap:
      case vke::PipelineType::ellipticalDots:
      case vke::PipelineType::magnifyWhirlMosaic:
      case vke::PipelineType::noisyEllipticalDots:
      case vke::PipelineType::object:
      case vke::PipelineType::texturedPlane:
        return true;
      default:
        return false;
    }
  }

  // The pipelines that sample an object's textures as finely as its surface shows them, so that its distance says which
  // mip levels it needs. The lens of magnifyWhirlMosaic magnifies them and its mosaic jumps from texel to texel, and what
  // others displace or build from the vertices can be nearer than the object.
  [[nodiscard]] bool showsTexturesUnscaled(const vke::PipelineType pipelineType)
  {
    return cullsByBounds(pipelineType) && pipelineType != vke::PipelineType::magnifyWhirlMosaic;
  }

  // unscaled says that the object's pipeline shows its textures as finely as its surface (showsTexturesUnscaled)
  [[nodiscard]] vke::SlotTexels slotTexelsOf(const vke::RenderObject& object,
                                             const bool unscaled)
  {
    if (!unscaled)
    {
      return {};
    }

    return {
      .uvDensitySquared = object.getModel()->getUvDensitySquared(),
      .scaleSquared = vke::largestScaleSquared(object.getModelMatrix()),
      .textureScale = object.getTextureScale()
    };
  }

  void noteMaterialDemand(const vke::Material& material,
                          const float coords,
                          const bool seen)
  {
    material.getTexture()->getDemand().note(coords, seen);
    material.getSpecularMap()->getDemand().note(coords, seen);
  }

  // How many lists the point and spot light shadow maps need: one per cube face of each point light that has a map and
  // one per spot light that has one
  [[nodiscard]] size_t countShadowLists(const vke::LightingManager& lightingManager)
  {
    return 6 * lightingManager.getShadowedPointLights().size() + lightingManager.getShadowedSpotLights().size();
  }

  // How many lists one view's directional light shadow maps need: one per configured cascade of each directional light
  // that has a map, within the shadow quality's (at least the fitted ones)
  [[nodiscard]] size_t countDirectionalShadowLists(const vke::LightingManager& lightingManager)
  {
    size_t cascades = 0;

    for (const std::shared_ptr<vke::DirectionalLight>& light : lightingManager.getShadowedDirectionalLights())
    {
      cascades += std::min(light->getCascadeCount(), lightingManager.getShadowQuality().maxCascades);
    }

    return cascades;
  }

  // The camera block of the scene set (SceneCamera in shaders/common/SceneData.glsl)
  struct SceneCamera {
    glm::mat4 view;
    glm::mat4 proj;
  };

  // The velocity camera block of the velocity set (VelocityCamera in shaders/common/VelocityData.glsl): the
  // view-projection of this frame and of the one before, both without any jitter
  struct VelocityCamera {
    glm::mat4 viewProjection;
    glm::mat4 previousViewProjection;
  };

  [[nodiscard]] vke::ObjectData makeObjectData(const glm::mat4& model,
                                               const uint32_t pickId)
  {
    return {
      .model = model,
      .normalMatrix = glm::mat3x4(glm::transpose(glm::inverse(glm::mat3(model)))),
      .pickId = pickId,
      .reflectivity = 0.0f,
      .flags = 0,
      .alphaCutoff = 0.0f
    };
  }

  // A render object's table entry. Its texture scroll must have been advanced to this frame.
  void writeEntry(vke::ObjectData& entry,
                  const vke::RenderObject& object,
                  const uint32_t pickId,
                  const uint32_t flags,
                  const float alphaCutoff)
  {
    entry = makeObjectData(object.getModelMatrix(), pickId);
    entry.reflectivity = object.getReflectivity();
    entry.flags = flags;
    entry.alphaCutoff = alphaCutoff;
    entry.textureTransform = object.getTextureTransform();
  }

  // A memory barrier from one scope to another, recorded now
  void recordMemoryBarrier(const vke::CommandBuffer& commandBuffer,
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

} // namespace

namespace vke {

  namespace {

    // Objects a worker takes at a time when the object table is written: enough that taking a piece costs little
    // beside it
    constexpr uint32_t s_objectEntryGrain = 512;

    // Slot blocks a worker fits again at a time, as many slots as a piece of a list's culling
    constexpr uint32_t s_slotBlockGrain = 32;

    // Slots a worker takes at a time when their texture demand is found, each a small part of writing its entry
    constexpr uint32_t s_demandGrain = 1024;

    // The slots a worker chooses levels of detail for at a time
    constexpr uint32_t s_levelGrain = 1024;

    // Draw candidates a worker tests against a frustum at a time
    constexpr uint32_t s_cullGrain = 2048;

    // Slots a worker tests against the faces of a point or spot light's shadow map at a time
    constexpr uint32_t s_shadowCasterGrain = 1024;

    // The parallel loop of SlotOrder::cut
    [[nodiscard]] auto cullRanges(JobPool* const pool)
    {
      return [pool](const uint32_t count, auto&& body) { parallelRanges(pool, count, s_cullGrain, body); };
    }

    // Whether the view samples directional shadow maps: every raster view that wants them does, a traced one never
    [[nodiscard]] bool samplesShadowMaps(const RenderInfo& view,
                                         const bool rayTraced)
    {
      return view.directionalShadows && !rayTraced;
    }

    [[nodiscard]] bool anySamplesShadowMaps(const std::span<const RenderInfo> views,
                                            const bool rayTraced)
    {
      return std::ranges::any_of(views, [rayTraced](const RenderInfo& view) {
        return samplesShadowMaps(view, rayTraced);
      });
    }

    // The cascades slice the view's frustum, with what its scene projection uses
    CascadeCamera cascadeCameraOf(const RenderInfo& view)
    {
      return {
        .view = view.viewMatrix,
        .fieldOfViewDegrees = view.fieldOfView,
        .aspect = static_cast<float>(view.extent.width) / static_cast<float>(view.extent.height),
        .nearPlane = view.nearPlane
      };
    }

  } // namespace

  Renderer3D::Renderer3D(std::shared_ptr<LogicalDevice> logicalDevice,
                         std::shared_ptr<AssetManager> assetManager)
    : DeviceObject(std::move(logicalDevice)), m_assetManager(std::move(assetManager))
  {
    createCommandPool();

    createDescriptorPool();

    m_mousePicker = std::make_shared<MousePicker>(m_logicalDevice);

    createDescriptorSets();

    createSceneDescriptorSet();

    m_skinningPass = std::make_unique<SkinningPass>(m_logicalDevice);

    if (m_logicalDevice->getPhysicalDevice()->supportsRayTracing())
    {
      m_skinTracer = std::make_unique<SkinTracer>(m_logicalDevice);
      m_rayTracer = std::make_unique<RayTracer>(m_logicalDevice, m_assetManager, m_descriptorPool, m_skyUniform);
    }
  }

  void Renderer3D::destroyVulkanObjects()
  {
    // The lists of what to render hold the application's resources, the retained batches' between frames too
    createNewFrame();
    m_submitted = {};
    m_mousePicker->clearObjectsToMousePick(0);

    // In reverse order of creation
    m_cloudToRender.reset();
    m_rayTracer.reset();
    m_skinTracer.reset();
    m_skinningPass.reset();

    const auto shutDown = [](auto& object) {
      if (object)
      {
        object->shutdown();
        object.reset();
      }
    };

    shutDown(m_outlineColorsDescriptorSet);
    shutDown(m_outlineColorsUniform);
    shutDown(m_cubeMapDescriptorSet);
    shutDown(m_noiseDescriptorSet);
    shutDown(m_velocityDescriptorSet);
    shutDown(m_velocityCameraUniform);
    shutDown(m_sceneDescriptorSet);
    shutDown(m_skyUniform);
    shutDown(m_cameraUniform);
    m_objectTable.reset();
    shutDown(m_cubeMapTexture);
    shutDown(m_noiseTexture);
    m_mousePicker->shutdown();

    m_descriptorPool.clear();
    m_commandPool.clear();

    m_assetManager.reset();
  }

  void Renderer3D::recordSkinning(const CommandBuffer& commandBuffer,
                                  const PipelineManager& pipelineManager,
                                  const uint32_t currentFrame) const
  {
    m_skinningPass->record(commandBuffer, pipelineManager.getSkinningPipeline(), currentFrame);
  }

  void Renderer3D::poseRigs()
  {
    const std::shared_ptr<JobPool> pool = m_assetManager->getJobPool();

    m_skinningPass->takePoses(m_keptRigs, { .count = m_sceneFrame, .rate = m_poseUpdateRate, .cameras = m_poseCameras,
                                            .pool = pool.get() });
  }

  void Renderer3D::notePoseCameras(const std::span<const RenderInfo> views)
  {
    m_poseCameras.clear();

    if (!m_poseUpdateRate.isEnabled())
    {
      return;
    }

    for (const RenderInfo& view : views)
    {
      m_poseCameras.push_back(makeLodCamera(glm::vec3(glm::inverse(view.viewMatrix)[3]), view.getProjectionMatrix(),
                                            static_cast<float>(view.extent.height), 1.0f));
    }
  }

  void Renderer3D::prepareSkinning(const std::span<const RenderInfo> views,
                                   const LightingManager& lightingManager,
                                   const bool rayTraced)
  {
    if (!m_keptRigs.empty())
    {
      gatherRigVisibility(views, lightingManager, rayTraced);
    }

    m_skinningPass->prepare(m_keptRigs, { .count = m_sceneFrame, .velocity = anyRecordsVelocity(views),
                                          .visibility = &m_rigVisibility, .levelOfDetail = m_levelOfDetail,
                                          .cameras = m_lodCameras });
  }

  void Renderer3D::gatherRigVisibility(const std::span<const RenderInfo> views,
                                       const LightingManager& lightingManager,
                                       const bool rayTraced)
  {
    m_rigVisibility.clear();

    if (showsRigsAnywhere({
      .displacesRigs = m_displacesRigs,
      .rayTraced = rayTraced,
      .bendsRays = m_tracedSummary.hasAny(s_traceReflective | s_traceRefractive),
      .volumeSurfaces = !m_volumeSurfacesToRender.empty()
    }))
    {
      m_rigVisibility.showAll();
      return;
    }

    for (const RenderInfo& view : views)
    {
      const glm::mat4 projection = view.getProjectionMatrix();

      // A shadow ray is lifted off a coarse level by up to a quarter of half the view's height (LodError.glsl), and by
      // about a pixel more for what the depth is off by (DeferredPosition.glsl)
      const float lift = rayTraced ? 0.3f / std::abs(projection[1][1]) : 0.0f;
      m_rigVisibility.addLiftedView(Frustum::fromViewProjection(projection * view.viewMatrix), view.nearPlane, lift);
    }

    if (rayTraced)
    {
      addTracedShadows(lightingManager);
    }
    else
    {
      addMappedShadows(views, lightingManager);
    }
  }

  void Renderer3D::addTracedShadows(const LightingManager& lightingManager)
  {
    // For the rounding of a ray; how far off its surface it starts is in the views (gatherRigVisibility)
    constexpr float rounding = 1e-3f;

    for (const std::shared_ptr<Light>& light : lightingManager.getDirectionalLightsToRender())
    {
      if (light->castsShadows())
      {
        m_rigVisibility.addDirectionalLight(static_cast<const DirectionalLight&>(*light).getDirection(), rounding);
      }
    }

    for (const auto* lights : { &lightingManager.getPointLightsToRender(), &lightingManager.getSpotLightsToRender() })
    {
      for (const std::shared_ptr<Light>& light : *lights)
      {
        if (light->castsShadows())
        {
          m_rigVisibility.addPositionalLight(light->getPosition(), light->getRange(), rounding);
        }
      }
    }
  }

  void Renderer3D::addMappedShadows(const std::span<const RenderInfo> views,
                                    const LightingManager& lightingManager)
  {
    const auto lookupReach = [](const Light& light) {
      return shadowLookupReach(light.getShadowBias(), light.getShadowFilterRadius());
    };

    for (const std::shared_ptr<DirectionalLight>& light : lightingManager.getShadowedDirectionalLights())
    {
      float texel = 0.0f;

      for (const RenderInfo& view : views)
      {
        const DirectionalCascades fitted = light->fitCascades(cascadeCameraOf(view), view.farPlane, {});

        for (uint32_t cascade = 0; cascade < fitted.count; ++cascade)
        {
          texel = std::max(texel, fitted.cascades[cascade].texelSize);
        }
      }

      m_rigVisibility.addDirectionalLight(light->getDirection(), texel * lookupReach(*light));
    }

    for (const std::shared_ptr<PointLight>& light : lightingManager.getShadowedPointLights())
    {
      const float texel = pointShadowTexelPerDepth(static_cast<float>(light->getShadowMapExtent().width));
      m_rigVisibility.addPositionalLight(light->getPosition(), light->getRange(), texel * lookupReach(*light));
    }

    for (const std::shared_ptr<SpotLight>& light : lightingManager.getShadowedSpotLights())
    {
      const float texel = spotShadowTexelPerDepth(light->getConeAngle() * 2.0f,
                                                  static_cast<float>(light->getShadowMapExtent().width));
      m_rigVisibility.addPositionalLight(light->getPosition(), light->getRange(), texel * lookupReach(*light));
    }
  }

  bool Renderer3D::anyRecordsVelocity(const std::span<const RenderInfo> views)
  {
    return std::ranges::any_of(views, [](const RenderInfo& view) { return view.velocity; });
  }

  void Renderer3D::beginFrame() const
  {
    m_skinningPass->beginFrame();

    if (m_rayTracer)
    {
      m_rayTracer->beginFrame();
    }
  }

  void Renderer3D::submitted() const
  {
    m_skinningPass->submitted();
    m_mousePicker->submitted();

    if (m_rayTracer)
    {
      m_rayTracer->submitted();
    }
  }

  void Renderer3D::renderShadowMaps(const std::shared_ptr<LightingManager>& lightingManager,
                                    const std::shared_ptr<CommandBuffer>& commandBuffer,
                                    const std::shared_ptr<PipelineManager>& pipelineManager,
                                    const uint32_t currentFrame) const
  {
    const ShadowDrawLists lists {
      .pointLightFaceRuns = m_keptShadows.getPointLists(),
      .spotLightRuns = m_keptShadows.getSpotLists(),
      .volumePointLightFaceRuns = std::span(m_volumePointShadowFaceRuns).first(m_keptShadows.getPointLists().size()),
      .volumeSpotLightRuns = std::span(m_volumeSpotShadowRuns).first(m_keptShadows.getSpotLists().size())
    };

    lightingManager->renderShadowMaps(commandBuffer, pipelineManager, lists,
                                      m_sceneDescriptorSet->getDescriptorSet(currentFrame), currentFrame);
  }

  bool Renderer3D::hasDirectionalShadowMaps(const size_t viewIndex) const
  {
    return !m_viewLists[viewIndex].directionalCascades.empty();
  }

  void Renderer3D::renderDirectionalShadowMaps(const std::shared_ptr<LightingManager>& lightingManager,
                                               const std::shared_ptr<CommandBuffer>& commandBuffer,
                                               const std::shared_ptr<PipelineManager>& pipelineManager,
                                               const size_t viewIndex,
                                               const uint32_t currentFrame) const
  {
    const ViewDrawLists& lists = m_viewLists[viewIndex];

    lightingManager->renderDirectionalShadowMaps(commandBuffer, pipelineManager,
                                                 std::span(lists.directionalShadowRuns).first(lists.directionalShadowCount),
                                                 std::span(lists.volumeDirectionalShadowRuns).first(lists.directionalShadowCount),
                                                 lists.directionalCascades,
                                                 m_sceneDescriptorSet->getDescriptorSet(currentFrame), currentFrame);
  }

  void Renderer3D::updateSceneData(const std::span<const RenderInfo> views,
                                   const size_t pickingView,
                                   const std::shared_ptr<LightingManager>& lightingManager,
                                   const std::shared_ptr<PipelineManager>& pipelineManager,
                                   const bool rayTraced)
  {
    assert(!views.empty() && pickingView < views.size());

    const uint32_t currentFrame = views.front().currentFrame;

    notePoseCameras(views);
    listLodCameras(views);

    // Before the objects' flags are written
    prepareSkinning(views, *lightingManager, rayTraced);

    gatherVolumeChunks();

    size_t volumeSubmissionChunks = 0;
    size_t volumeOutlineChunks = 0;

    for (size_t i = 0; i < m_volumeDrawChunks.size(); ++i)
    {
      (i < m_volumeSurfacesToRender.size() ? volumeSubmissionChunks : volumeOutlineChunks) += m_volumeDrawChunks[i].chunkCount;
    }

    const size_t objectCount = m_submitted.getObjects().size() + m_outlineObjects.size() + m_volumeDrawChunks.size();

    const size_t slotCount = drawSlotCapacity({
      .shadowLists = countShadowLists(*lightingManager),
      .directionalShadowLists =
        anySamplesShadowMaps(views, rayTraced) ? countDirectionalShadowLists(*lightingManager) : 0,
      .submissions = m_submitted.getObjects().size(),
      .pickable = m_mousePicker->m_picks.size(),
      .outlines = m_outlineObjects.size(),
      .volumeSubmissionChunks = volumeSubmissionChunks,
      .volumeOutlineChunks = volumeOutlineChunks
    }, views.size());

    if (m_objectTable->reserve(currentFrame, objectCount, slotCount))
    {
      // Only this frame's set: the others may still be in use by frames in flight.
      m_sceneDescriptorSet->updateDescriptorSet(currentFrame, [this](const vk::DescriptorSet descriptorSet, const size_t frame)
      {
        return getSceneDescriptorWrites(descriptorSet, frame);
      });
    }

    prepareDemand(views, rayTraced);

    writeObjectTable(views, currentFrame);

    selectLevels(m_objectTable->getEntries(currentFrame));

    if (rayTraced && m_rayTracer)
    {
      assignRayViewClasses(views, *lightingManager, currentFrame);
    }

    // The lists are cut short at the buffer's end (buildDrawRuns), which the capacity formula never reaches
    [[maybe_unused]] const uint32_t slotsWritten = buildDrawLists(currentFrame, views, pickingView, *lightingManager,
                                                                  rayTraced);

    // What every view draws from the same buffers, written once rather than per view
    updateOutlineColors(currentFrame);

    buildLineBatches();

    pipelineManager->uploadLines(currentFrame, m_lineBatches);
  }

  bool Renderer3D::wantsViewsInOrder() const
  {
    return std::ranges::any_of(m_particleSystemsToRender, [](const ParticleSystemSubmission& submission) {
      return submission.system->wantsSortReadback();
    });
  }

  size_t Renderer3D::countViewDraws(const size_t viewIndex) const
  {
    const ViewDrawLists& lists = m_viewLists[viewIndex];

    size_t draws = lists.volumeRuns.size() + lists.outlineRuns.size() + lists.outlineAlphaTestedRuns.size() +
                   lists.volumeOutlineRuns.size();

    for (const auto& [pipelineType, runs] : lists.pipelineRuns)
    {
      draws += runs.size();
    }

    for (size_t i = 0; i < lists.directionalShadowCount; ++i)
    {
      draws += lists.directionalShadowRuns[i].size() + lists.volumeDirectionalShadowRuns[i].size();
    }

    return draws;
  }

  void Renderer3D::recordViewUniforms(const RenderInfo& viewInfo,
                                      const std::shared_ptr<LightingManager>& lightingManager,
                                      const std::shared_ptr<PipelineManager>& pipelineManager,
                                      const size_t viewIndex,
                                      const bool rayTracing,
                                      const bool picking) const
  {
    const CommandBuffer& commandBuffer = *viewInfo.commandBuffer;

    vk::PipelineStageFlags2 shaderStages = vk::PipelineStageFlagBits2::eAllGraphics | vk::PipelineStageFlagBits2::eComputeShader;

    if (m_rayTracer)
    {
      shaderStages |= vk::PipelineStageFlagBits2::eRayTracingShaderKHR;
    }

    constexpr vk::AccessFlags2 reads = vk::AccessFlagBits2::eUniformRead | vk::AccessFlagBits2::eShaderStorageRead;

    // Earlier views' reads of the uniforms finish before the writes
    recordMemoryBarrier(commandBuffer, shaderStages, reads, vk::PipelineStageFlagBits2::eAllTransfer,
                        vk::AccessFlagBits2::eTransferWrite);

    // The picking pass reads the scene camera without the jitter, which recordJitteredSceneCamera then adds
    recordCameraUniforms(viewInfo, !(picking && isMousePickingActive()));

    const SkyUniform sky = skyUniform(*viewInfo.sky);

    m_skyUniform->recordUpdate(commandBuffer, viewInfo.currentFrame, &sky);

    lightingManager->recordViewUniforms(commandBuffer, viewInfo.currentFrame, viewInfo.viewPosition,
                                        viewInfo.viewMask, viewInfo.lightTileBase);

    lightingManager->recordDirectionalShadows(commandBuffer, viewInfo.currentFrame, m_viewLists[viewIndex].directionalCascades);

    pipelineManager->recordViewUniforms(viewInfo);

    for (const auto& system : m_smokeSystemsToRender)
    {
      system->recordViewUniforms(viewInfo);
    }

    if (rayTracing && m_rayTracer)
    {
      m_rayTracer->recordViewUniforms(viewInfo, m_rayViewClasses.getCullMask(viewIndex));
    }

    recordMemoryBarrier(commandBuffer, vk::PipelineStageFlagBits2::eAllTransfer, vk::AccessFlagBits2::eTransferWrite,
                        shaderStages, reads);

    pipelineManager->recordParticleSort(viewInfo, m_particleSystemsToRender);
  }

  void Renderer3D::recordJitteredSceneCamera(const RenderInfo& viewInfo) const
  {
    const CommandBuffer& commandBuffer = *viewInfo.commandBuffer;

    // The earlier write of the camera is in the source scope too, so the two writes are ordered with no draw between
    recordMemoryBarrier(commandBuffer,
                        vk::PipelineStageFlagBits2::eAllGraphics | vk::PipelineStageFlagBits2::eComputeShader
                          | vk::PipelineStageFlagBits2::eAllTransfer,
                        vk::AccessFlagBits2::eUniformRead | vk::AccessFlagBits2::eTransferWrite,
                        vk::PipelineStageFlagBits2::eAllTransfer, vk::AccessFlagBits2::eTransferWrite);

    recordSceneCamera(viewInfo, true);

    recordMemoryBarrier(commandBuffer, vk::PipelineStageFlagBits2::eAllTransfer, vk::AccessFlagBits2::eTransferWrite,
                        vk::PipelineStageFlagBits2::eAllGraphics, vk::AccessFlagBits2::eUniformRead);
  }

  void Renderer3D::recordSceneCamera(const RenderInfo& viewInfo,
                                     const bool jittered) const
  {
    const SceneCamera camera {
      .view = viewInfo.viewMatrix,
      .proj = jittered ? viewInfo.getJitteredProjectionMatrix() : viewInfo.getProjectionMatrix()
    };

    m_cameraUniform->recordUpdate(*viewInfo.commandBuffer, viewInfo.currentFrame, &camera);
  }

  void Renderer3D::recordCameraUniforms(const RenderInfo& viewInfo,
                                        const bool jittered) const
  {
    recordSceneCamera(viewInfo, jittered);

    // A view that records no velocity leaves its block alone
    if (viewInfo.velocity)
    {
      const VelocityCamera velocityCamera {
        .viewProjection = viewInfo.getProjectionMatrix() * viewInfo.viewMatrix,
        .previousViewProjection = viewInfo.previousViewProjection
      };

      m_velocityCameraUniform->recordUpdate(*viewInfo.commandBuffer, viewInfo.currentFrame, &velocityCamera);
    }
  }

  void Renderer3D::gatherVolumeChunks()
  {
    m_volumeChunks.clear();
    m_volumeDrawChunks.clear();

    // The volume entries follow the render submissions' and the outlines'
    auto slot = static_cast<uint32_t>(m_submitted.getObjects().size() + m_outlineObjects.size());

    uint32_t drawnTotal = 0;

    const auto gather = [&](const std::vector<VolumeSurfaceDraw>& draws) {
      for (const VolumeSurfaceDraw& draw : draws)
      {
        const auto firstChunk = static_cast<uint32_t>(m_volumeChunks.size());

        for (const DisplayedChunk& chunk : draw.surface->getDisplayedChunks())
        {
          m_volumeChunks.push_back({ chunk.mesh, transformAABB(chunk.localBounds, draw.modelMatrix) });
        }

        m_volumeDrawChunks.push_back({ slot++, firstChunk, static_cast<uint32_t>(m_volumeChunks.size()) - firstChunk });
      }
    };

    gather(m_volumeSurfacesToRender);

    for (const VolumeDrawChunks& draw : m_volumeDrawChunks)
    {
      drawnTotal += draw.chunkCount;
    }

    gather(m_volumeOutlines);

    m_volumeChunkCounts.total = drawnTotal;
  }

  void Renderer3D::gatherTracedVolumeChunks()
  {
    m_tracedVolumeChunks.clear();

    // The submitted surfaces only, whole: shadows and reflections reach chunks outside the view
    for (size_t i = 0; i < m_volumeSurfacesToRender.size(); ++i)
    {
      const VolumeSurfaceDraw& draw = m_volumeSurfacesToRender[i];
      const VolumeDrawChunks& chunks = m_volumeDrawChunks[i];

      for (uint32_t c = chunks.firstChunk; c < chunks.firstChunk + chunks.chunkCount; ++c)
      {
        const Mesh* mesh = m_volumeChunks[c].mesh;

        if (mesh->hasBLAS())
        {
          const uint32_t shadowBits = draw.surface->castsShadows() ? m_rayViewClasses.getCasterBits(draw.viewMask) : 0u;
          const uint32_t instanceMask = m_rayViewClasses.getVisibility(draw.viewMask) | shadowBits;

          m_tracedVolumeChunks.push_back({ mesh, draw.modelMatrix, instanceMask, draw.surface->getPalette() });
        }
      }
    }
  }

  void Renderer3D::writeObjectTable(const std::span<const RenderInfo> views,
                                    const uint32_t currentFrame)
  {
    prepareVelocity(views, currentFrame,
                    m_submitted.getObjects().size() + m_outlineObjects.size() + m_volumeDrawChunks.size());

    ObjectData* entries = m_objectTable->getEntries(currentFrame);

    // The previous models share the entries' slots; written only while a view records velocity
    glm::mat4* previous = m_velocityActive ? m_objectTable->getPreviousModels(currentFrame) : nullptr;

    m_outlineLevels.clear();

    writeSubmissionSlots(currentFrame, entries, previous);
    listAlphaCutouts();

    if (m_notesDemand)
    {
      noteSubmissionDemand();
    }

    // The outlines' entries follow the render submissions'
    entries += m_submitted.getObjects().size();
    previous = previous ? previous + m_submitted.getObjects().size() : nullptr;

    for (size_t i = 0; i < m_outlineObjects.size(); ++i)
    {
      const auto& outlined = m_outlineObjects[i].object;
      writeObjectEntry(entries[i], previous ? previous + i : nullptr, *outlined, 0, outlineAlphaCutout(outlined.get()));
    }

    // The volume surfaces' entries, one per submission and outline, shared by all of its chunks. They are not in
    // m_slotKeys and m_slotBounds, which hold render objects' slots only; the chunks are in m_volumeChunks.
    entries += m_outlineObjects.size();
    previous = previous ? previous + m_outlineObjects.size() : nullptr;

    for (size_t i = 0; i < m_volumeDrawChunks.size(); ++i)
    {
      const VolumeSurfaceDraw& draw = getVolumeDraw(i);
      entries[i] = makeObjectData(draw.modelMatrix, draw.pickId);

      if (previous)
      {
        previous[i] = draw.surface->getTransformHistory().advance(draw.modelMatrix, m_sceneFrame);
      }
    }
  }

  void Renderer3D::writeSubmissionSlots(const uint32_t currentFrame,
                                        ObjectData* entries,
                                        glm::mat4* previous)
  {
    const auto submissions = static_cast<uint32_t>(m_submitted.getObjects().size());

    m_slotChanges.beginFrame(submissions);
    m_keptShadows.resizeSlots(submissions);
    m_slotBlocks.resize(submissions);

    if (m_rayTracer)
    {
      m_tracedInputs.beginWrite(submissions);
    }

    // A write that threw may have computed slots again without saying so
    if (m_slotVisits.isUnfinished())
    {
      m_slotChanges.noteChange();
      m_keptShadows.invalidate();
      m_slotBlocks.markAll();
    }

    // Also drops what the last frame's outlines appended
    m_slotKeys.resize(submissions);
    m_slotBounds.resize(submissions);
    m_slotFlags.resize(submissions);
    m_slotCutouts.resize(submissions);
    m_slotTexels.resize(submissions);
    m_levelScales.resize(submissions);

    const TableCopy copy {
      .entries = entries,
      .previous = previous,
      .entriesWrittenAt = m_objectTable->getEntriesWrittenAt(currentFrame),
      .previousWrittenAt = m_objectTable->getPreviousWrittenAt(currentFrame)
    };

    beginSlotVisits(currentFrame, copy);

    // What a slot reads and advances of its own object, on the pool's free workers too. An object submitted twice has
    // its scroll and history advanced by each of its slots in turn, so such a frame is written by this thread alone.
    const std::shared_ptr<JobPool> pool = m_submitted.hasDuplicates() ? nullptr : m_assetManager->getJobPool();

    parallelRanges(pool.get(), m_slotVisits.getCount(), s_objectEntryGrain,
                   [&](const uint32_t begin, const uint32_t end) {
      bool content = false;

      for (uint32_t i = begin; i < end; ++i)
      {
        writeSubmissionSlot(m_slotVisits.getSlot(i), copy, content);
      }

      if (content)
      {
        m_slotChanges.noteMarked();
      }
    });

    // On the pool even where the slots were not: it reads no object
    const std::shared_ptr<JobPool> refitPool = m_assetManager->getJobPool();

    m_slotBlocks.refit(m_slotBounds, m_submitted.getInScene(), [&refitPool](const uint32_t count, auto&& body) {
      parallelRanges(refitPool.get(), count, s_slotBlockGrain, body);
    });

    // Only once all are written, so that a frame that threw is caught up by the next
    m_slotVisits.commit();
    m_objectTable->setEntriesWrittenAt(currentFrame, m_slotChanges.getFrame());

    if (previous)
    {
      m_objectTable->setPreviousWrittenAt(currentFrame, m_slotChanges.getFrame());
    }
  }

  void Renderer3D::beginSlotVisits(const uint32_t currentFrame,
                                   const TableCopy& copy)
  {
    m_slotVisits.begin({
      .slots = static_cast<uint32_t>(m_submitted.getObjects().size()),
      .kept = m_submitted.getKeptCount(),
      .rebuilds = m_submitted.getRebuildCount(),
      .levels = m_levelOfDetail.isEnabled() ? Model::getLevelCountChanges() + 1 : 0,
      .sceneFrame = m_sceneFrame,
      .copy = currentFrame,
      .newCopy = copy.entriesWrittenAt == 0 || (copy.previous && copy.previousWrittenAt == 0),
      .duplicates = m_submitted.hasDuplicates(),
      .velocity = copy.previous != nullptr
    });
  }

  void Renderer3D::writeSubmissionSlot(const uint32_t slot,
                                       const TableCopy& copy,
                                       bool& content)
  {
    const RenderObject& object = *m_submitted.getObjects()[slot];

    const SlotState state {
      .revision = object.getRevision(),
      .pickId = m_submitted.getPickIds()[slot],
      .pipelineType = m_submitted.getPipelineTypes()[slot],
      .inScene = m_submitted.getInScene()[slot] != 0,
      .hasLevels = hasLevelsToChoose(object)
    };

    // A scrolling texture moves every frame
    const bool scrolls = object.getTextureScroll() != glm::vec2(0.0f);
    noteTracedSlot(slot, state, scrolls);

    // A block keeps the box of its slots in the scene apart
    if (m_slotChanges.isInScene(slot) != state.inScene)
    {
      m_slotBlocks.mark(slot);
    }

    const bool changed = m_slotChanges.update(slot, state, scrolls);

    if (changed)
    {
      recomputeSlot(slot, object, state, content);
    }

    // A copy of another frame in flight can be behind a slot that did not change in this one
    if (m_slotChanges.isBehind(slot, copy.entriesWrittenAt))
    {
      writeEntry(copy.entries[slot], object, state.pickId, m_slotFlags[slot], m_slotCutouts[slot].cutoff);
    }

    bool moved = false;

    if (copy.previous)
    {
      m_slotVisits.keepHistory(object.getMarkedRevision(), object.getTransformHistory());
      moved = m_slotChanges.writePreviousModel(slot, changed, object.getTransformHistory(), object.getModelMatrix(),
                                               m_sceneFrame, copy.previousWrittenAt, copy.previous[slot]);
    }

    m_slotVisits.finishSlot(slot, object.getMarkedRevision(), changed, scrolls || moved);
  }

  void Renderer3D::recomputeSlot(const uint32_t slot,
                                 const RenderObject& object,
                                 const SlotState& state,
                                 bool& content)
  {
    SlotKey& key = m_slotKeys[slot];
    const Model* previousModel = key.model;
    const uint32_t previousLevel = key.level;
    const AABB previousBounds = m_slotBounds[slot];

    const AlphaCutout cutout = alphaCutoutOf(state.pipelineType, object.getAlphaCutoff(), object.isTwoSided());
    m_slotCutouts[slot] = cutout;
    m_slotFlags[slot] = computeSlot(object, cutout, key, m_slotBounds[slot]);
    m_slotTexels[slot] = slotTexelsOf(object, showsTexturesUnscaled(state.pipelineType));
    m_levelScales.set(slot, lodScaleSquaredOf(object));

    // selectLevels chooses again, and says so when its choice is another, so that a moving object's lists stay as they are
    if (m_levelScales.get(slot) >= 0.0f && key.model == previousModel)
    {
      key.level = previousLevel;
    }

    const bool replaced = m_slotChanges.replaceContent(slot, {
      .object = &object,
      .model = key.model,
      .material = key.material,
      .variant = key.variant,
      .alphaCutoff = cutout.cutoff,
      .cullsBack = cutout.cullsBack,
      .inScene = state.inScene
    });

    if (replaced || key.level != previousLevel)
    {
      m_slotChanges.markSlot(slot);
      content = true;
    }

    if (isAnotherBox(previousBounds, m_slotBounds[slot]))
    {
      m_keptShadows.getSlotMarks().mark(slot);
      m_slotBlocks.mark(slot);
    }
  }

  void Renderer3D::noteTracedSlot(const uint32_t slot,
                                  const SlotState& state,
                                  const bool scrolls)
  {
    if (!m_rayTracer)
    {
      return;
    }

    if (m_slotChanges.differs(slot, state))
    {
      m_tracedInputs.noteChanged(slot, m_slotChanges.isInScene(slot) != state.inScene);
    }
    else if (scrolls)
    {
      m_tracedInputs.noteScrolled(slot);
    }
  }

  void Renderer3D::listAlphaCutouts()
  {
    if (!m_slotChanges.changedSince(m_cutoutsListedAt))
    {
      return;
    }

    m_alphaCutoutObjects.clear();

    for (uint32_t slot = 0; slot < m_slotCutouts.size(); ++slot)
    {
      if (m_slotCutouts[slot].cutoff > 0.0f)
      {
        m_alphaCutoutObjects.emplace_back(m_submitted.getObjects()[slot], m_slotCutouts[slot]);
      }
    }

    std::ranges::sort(m_alphaCutoutObjects);

    m_cutoutsListedAt = m_slotChanges.getFrame();
  }

  void Renderer3D::prepareVelocity(const std::span<const RenderInfo> views,
                                   const uint32_t currentFrame,
                                   const size_t objectCount)
  {
    // Foliage, like the objects and volume surfaces, shows no motion over frames that rendered no view
    if (m_sceneFrame != m_renderedSceneFrame + 1)
    {
      m_previousFoliageTime = m_foliageTime;
    }

    m_renderedSceneFrame = m_sceneFrame;

    m_velocityActive = anyRecordsVelocity(views);

    // No rendered view records velocity: nothing holds the previous models, which come back with the next want
    if (!m_velocityActive)
    {
      m_objectTable->releasePrevious();

      return;
    }

    // At least one entry, so the set's buffer is valid even for a frame of foliage alone
    if (m_objectTable->reservePrevious(currentFrame, std::max<size_t>(objectCount, 1)))
    {
      // Only this frame's set, as for the scene set
      m_velocityDescriptorSet->updateDescriptorSet(currentFrame,
        [this](const vk::DescriptorSet descriptorSet, const size_t frame)
      {
        return std::array { vk::WriteDescriptorSet {
          .dstSet = descriptorSet,
          .dstBinding = 0,
          .descriptorCount = 1,
          .descriptorType = vk::DescriptorType::eStorageBuffer,
          .pBufferInfo = &m_objectTable->getPreviousModelsBufferInfo(static_cast<uint32_t>(frame))
        }};
      });
    }
  }

  const Renderer3D::VolumeSurfaceDraw& Renderer3D::getVolumeDraw(const size_t index) const
  {
    return index < m_volumeSurfacesToRender.size() ? m_volumeSurfacesToRender[index]
                                                   : m_volumeOutlines[index - m_volumeSurfacesToRender.size()];
  }

  void Renderer3D::writeObjectEntry(ObjectData& entry,
                                    glm::mat4* previousEntry,
                                    const RenderObject& object,
                                    const uint32_t pickId,
                                    const AlphaCutout cutout)
  {
    m_slotKeys.emplace_back();
    m_slotBounds.emplace_back();

    const uint32_t flags = computeSlot(object, cutout, m_slotKeys.back(), m_slotBounds.back());

    writeEntry(entry, object, pickId, flags, cutout.cutoff);

    if (previousEntry)
    {
      *previousEntry = object.getTransformHistory().advance(object.getModelMatrix(), m_sceneFrame);
    }

    noteOutlineSlot(static_cast<uint32_t>(m_slotKeys.size() - 1), object, flags, cutout.cutoff > 0.0f,
                    lodScaleSquaredOf(object));
  }

  uint32_t Renderer3D::computeSlot(const RenderObject& object,
                                   const AlphaCutout cutout,
                                   SlotKey& key,
                                   AABB& bounds) const
  {
    // One time for the whole frame, so every submission, view and pass sees the texture at the same place. At a speed of
    // zero this stops the object's scroll clock.
    object.advanceTextureScroll(m_frameTime);

    const glm::mat4 model = object.getModelMatrix();
    const Model* mesh = object.getModel().get();

    key = { mesh, object.getMaterial().get(),
            variantBits({ .twoSided = object.isTwoSided(), .alphaCutout = cutout.cutoff > 0.0f }) };

    bounds = transformAABB(mesh->getBounds(), model);

    return objectFlags(model, object.isTwoSided()) | (cutout.cullsBack ? s_objectCullBackFlag : 0u)
           | (mesh->hasSkinMotion() ? s_objectSkinnedFlag : 0u);
  }

  bool Renderer3D::hasLevelsToChoose(const RenderObject& object) const
  {
    return m_levelOfDetail.isEnabled() && object.getModel()->getLodCount() > 0;
  }

  float Renderer3D::lodScaleSquaredOf(const RenderObject& object) const
  {
    return hasLevelsToChoose(object)
      ? largestScaleSquared(object.getModelMatrix())
      : -1.0f;
  }

  void Renderer3D::noteOutlineSlot(const uint32_t slot,
                                   const RenderObject& object,
                                   const uint32_t flags,
                                   const bool cutout,
                                   const float lodScaleSquared)
  {
    SlotDemand demand;

    if (m_notesDemand)
    {
      demand = slotDemandOf(slotTexelsOf(object, true), m_slotBounds[slot], slotViewMask(slot), cutout,
                            m_textureCameras, m_textureViews, m_tracesObjects);

      // An outline samples the texture only to cut the object out
      if (cutout && demand.coords != SlotDemand::s_none)
      {
        noteMaterialDemand(*object.getMaterial(), demand.coords, demand.seen);
      }
    }

    if (lodScaleSquared >= 0.0f)
    {
      m_outlineLevels.push_back({ &object, slot, flags, lodScaleSquared, demand.seen });
    }
  }

  void Renderer3D::updateOutlineColors(const uint32_t currentFrame)
  {
    if (m_outlineColors.empty())
    {
      return;
    }

    std::array<glm::vec4, s_maxOutlineColors + 1> colors{};
    std::ranges::copy(m_outlineColors, colors.begin());

    m_outlineColorsUniform->update(currentFrame, colors.data());
  }

  void Renderer3D::prepareDemand(const std::span<const RenderInfo> views,
                                 const bool rayTraced)
  {
    m_notesDemand = m_assetManager->beginDemand();
    m_tracesObjects = rayTraced;
    m_textureCameras.clear();
    m_textureViews.clear();

    if (!m_notesDemand)
    {
      return;
    }

    for (const RenderInfo& view : views)
    {
      const glm::mat4 projection = view.getProjectionMatrix();

      m_textureCameras.push_back(makeTextureCamera(glm::vec3(glm::inverse(view.viewMatrix)[3]), projection,
                                                   static_cast<float>(view.extent.height)));
      m_textureViews.push_back({ Frustum::fromViewProjection(projection * view.viewMatrix), view.viewMask });
    }
  }

  void Renderer3D::noteSubmissionDemand()
  {
    const auto submissions = static_cast<uint32_t>(m_submitted.getObjects().size());

    // Every result is written again, so what a walk that threw left behind is never noted
    m_slotDemands.resize(submissions);

    const std::shared_ptr<JobPool> pool = m_assetManager->getJobPool();

    parallelRanges(pool.get(), submissions, s_demandGrain, [&](const uint32_t begin, const uint32_t end) {
      for (uint32_t slot = begin; slot < end; ++slot)
      {
        m_slotDemands[slot] = slotDemandOf(m_slotTexels[slot], m_slotBounds[slot], slotViewMask(slot),
                                           m_slotCutouts[slot].cutoff > 0.0f, m_textureCameras, m_textureViews,
                                           m_tracesObjects);
      }
    });

    // Here, as noting a texture's demand and its alerts are for one thread
    foldSlotDemands(m_slotDemands,
                    [this](const uint32_t slot) { return m_slotKeys[slot].material; },
                    [](const Material* material, const float coords, const bool seen) {
                      noteMaterialDemand(*material, coords, seen);
                    });
  }

  struct Renderer3D::LevelPass {
    Renderer3D& renderer;
    ObjectData* entries;
    LevelViews views;

    [[nodiscard]] bool hasLevels(const uint32_t slot) const { return renderer.m_levelScales.get(slot) >= 0.0f; }

    void allow(const uint32_t slot) const
    {
      // The shadow lists take every submission
      allowSlotLevel(renderer.m_submitted.getObjects()[slot]->getLodState(), views, renderer.m_slotBounds[slot],
                     renderer.slotViewMask(slot), true,
                     !cullsByBounds(renderer.m_submitted.getPipelineTypes()[slot]));
    }

    // Whether the slot is drawn coarser than selected
    [[nodiscard]] bool choose(const uint32_t slot) const
    {
      SlotKey& key = renderer.m_slotKeys[slot];
      const SlotLevel chosen = chooseSlotLevel(renderer.m_submitted.getObjects()[slot]->getLodState(), *key.model,
                                               renderer.m_levelScales.get(slot), renderer.m_levelOfDetail.finestLevel);

      // The lists are sorted by level
      if (key.level != chosen.level)
      {
        renderer.m_slotChanges.markSlot(slot);
        renderer.m_slotChanges.noteMarked();
        key.level = chosen.level;
      }

      // Written whatever the level, as an entry left from an earlier frame may hold its error bits
      entries[slot].flags = renderer.m_slotFlags[slot] | chosen.errorBits;

      if (renderer.m_notesDemand)
      {
        renderer.m_selectedLevels[slot] = static_cast<uint8_t>(chosen.selected);
      }

      return chosen.level > chosen.selected;
    }

    [[nodiscard]] uint32_t getOutlineCount() const
    {
      return static_cast<uint32_t>(renderer.m_outlineLevels.size());
    }

    void allowOutline(const uint32_t index) const
    {
      const OutlineLevel& outline = renderer.m_outlineLevels[index];

      allowSlotLevel(outline.object->getLodState(), views, renderer.m_slotBounds[outline.slot],
                     renderer.slotViewMask(outline.slot), false, false);
    }

    void chooseOutline(const uint32_t index) const
    {
      OutlineLevel& outline = renderer.m_outlineLevels[index];
      SlotKey& key = renderer.m_slotKeys[outline.slot];
      const SlotLevel chosen = chooseSlotLevel(outline.object->getLodState(), *key.model, outline.scaleSquared,
                                               renderer.m_levelOfDetail.finestLevel);

      // The outline lists are built every frame, so nothing is noted
      key.level = chosen.level;
      entries[outline.slot].flags = outline.flags | chosen.errorBits;
      outline.selected = chosen.selected;
    }
  };

  void Renderer3D::listLodCameras(const std::span<const RenderInfo> views)
  {
    m_lodCameras.clear();
    m_lodViewMasks.clear();

    for (const RenderInfo& view : views)
    {
      m_lodCameras.push_back(makeLodCamera(glm::vec3(glm::inverse(view.viewMatrix)[3]), view.getProjectionMatrix(),
                                           static_cast<float>(view.extent.height), m_levelOfDetail.pixelError));
      m_lodViewMasks.push_back(view.viewMask);
    }
  }

  void Renderer3D::selectLevels(ObjectData* entries)
  {
    const bool submissionLevels = m_levelScales.getCount() > 0;

    if (!submissionLevels && m_outlineLevels.empty())
    {
      return;
    }

    const auto submissions = static_cast<uint32_t>(m_submitted.getObjects().size());

    if (m_notesDemand)
    {
      m_selectedLevels.resize(submissions);
    }

    LevelPass pass { *this, entries, { m_lodCameras, m_lodViewMasks, m_sceneFrame } };

    const std::shared_ptr<JobPool> pool = m_assetManager->getJobPool();

    const uint32_t coarserObjects = chooseSlotLevels(pass, pool.get(), submissionLevels ? submissions : 0, s_levelGrain,
                                                     m_submitted.hasDuplicates());

    if (m_notesDemand)
    {
      noteLevelDemand();
    }

    m_assetManager->noteCoarserObjects(coarserObjects);
  }

  void Renderer3D::noteLevelDemand()
  {
    const std::span<RenderObject* const> objects = m_submitted.getObjects();
    const uint32_t count = m_levelScales.getCount() > 0 ? static_cast<uint32_t>(objects.size()) : 0;

    // Here, as noting a model's demand and its alerts are for one thread
    foldLevelDemands(count,
                     [this](const uint32_t slot) {
                       return m_levelScales.get(slot) >= 0.0f
                         ? LevelDemand { m_slotKeys[slot].model, m_selectedLevels[slot], m_slotDemands[slot].seen }
                         : LevelDemand {};
                     },
                     [objects](const uint32_t slot, const uint32_t level, const bool seen) {
                       objects[slot]->getModel()->getDemand().note(level, seen);
                     });

    for (const OutlineLevel& outline : m_outlineLevels)
    {
      outline.object->getModel()->getDemand().note(outline.selected, outline.seen);
    }
  }

  ViewMask Renderer3D::slotViewMask(const uint32_t slot) const
  {
    const std::span<const ViewMask> viewMasks = m_submitted.getViewMasks();

    return slot < viewMasks.size() ? viewMasks[slot] : m_outlineObjects[slot - viewMasks.size()].viewMask;
  }

  uint32_t Renderer3D::buildDrawLists(const uint32_t currentFrame,
                                      const std::span<const RenderInfo> views,
                                      const size_t pickingView,
                                      const LightingManager& lightingManager,
                                      const bool rayTraced)
  {
    sortDrawCandidates();

    if (lightingManager.hasMaskedShadows())
    {
      gatherCasterViewMasks();
    }

    const std::span<uint32_t> drawSlots = m_objectTable->getDrawSlots(currentFrame);

    uint32_t offset = buildShadowRuns(drawSlots, currentFrame, lightingManager);

    const AABB casterBounds = anySamplesShadowMaps(views, rayTraced) ? computeCasterBounds() : AABB{};

    // The picking lists, once, against the view the picking pass draws
    offset = buildPickLists(drawSlots, offset, views[pickingView]);

    if (m_viewLists.size() < views.size())
    {
      m_viewLists.resize(views.size());
    }

    for (size_t i = 0; i < views.size(); ++i)
    {
      ViewDrawLists& lists = m_viewLists[i];

      lists.viewMask = views[i].viewMask;

      // The same matrices the view's camera block gives the shaders, so the planes are the ones the vertex stages clip
      // against
      const Frustum camera = Frustum::fromViewProjection(views[i].getProjectionMatrix() * views[i].viewMatrix);

      if (samplesShadowMaps(views[i], rayTraced))
      {
        offset = buildDirectionalShadowRuns(drawSlots, offset, views[i], casterBounds, lightingManager, lists);
      }
      else
      {
        lists.directionalCascades.clear();
        lists.directionalShadowCount = 0;
      }

      offset = buildPipelineRuns(drawSlots, offset, camera, lists);

      offset = buildSceneVolumeRuns(drawSlots, offset, camera, views[i].viewMatrix, lists, i == 0);

      offset = buildOutlineRuns(drawSlots, offset, camera, lists);

      offset = buildVolumeRuns(drawSlots, offset, m_volumeSurfacesToRender.size(), m_volumeOutlines.size(), &camera,
                               { VolumeFilter::all, lists.viewMask }, lists.volumeOutlineRuns);
    }

    return offset;
  }

  void Renderer3D::gatherCasterViewMasks()
  {
    m_casterViewMasks.gather(m_submitted.getInScene(), m_submitted.getTracedViewMasks(), m_keptShadows.getSlotMarks());
  }

  bool Renderer3D::castsInto(const uint32_t slot,
                             const ViewMask lightMask) const
  {
    // The masks are only gathered while a light leaves a view out
    return slotShadowsLight(m_casterViewMasks.get(), slot, lightMask);
  }

  uint32_t Renderer3D::buildPickLists(std::span<uint32_t> drawSlots,
                                      uint32_t offset,
                                      const RenderInfo& pickView)
  {
    // Left by a frame whose render() threw: the lists are built again from the same pick list
    std::erase_if(m_mousePicker->m_candidates, [](const auto& candidate) { return !candidate.surface; });

    const std::optional<glm::ivec2> pixel = m_mousePicker->findCursorPixel();

    // Only the pixel under the cursor is read back, so nothing is drawn without one, and only what may cover it with one
    if (!pixel)
    {
      m_pickRuns.clear();
      m_pickAlphaTestedRuns.clear();
      m_volumePickRuns.clear();

      return offset;
    }

    const Frustum pickFrustum = Frustum::fromViewProjection(m_mousePicker->getPixelZoom(*pixel) *
                                                            pickView.getProjectionMatrix() * pickView.viewMatrix);

    offset = buildPickRuns(drawSlots, offset, pickFrustum, pickView.viewMask);

    return buildVolumeRuns(drawSlots, offset, 0, m_volumeSurfacesToRender.size(), &pickFrustum,
                           { VolumeFilter::pickable, pickView.viewMask }, m_volumePickRuns);
  }

  uint32_t Renderer3D::buildSceneVolumeRuns(std::span<uint32_t> drawSlots,
                                            uint32_t offset,
                                            const Frustum& camera,
                                            const glm::mat4& viewMatrix,
                                            ViewDrawLists& lists,
                                            const bool countsDrawn)
  {
    // The scene pass's chunks are drawn nearest first: their lit fragment shader (with its shadow lookups) is most of the
    // frame, and each chunk is its own draw, so the order costs nothing, while the grouping order (by mesh address) has
    // no relation to depth and shaded the fragments of chunks that nearer ones then hid
    const glm::vec3 eye(glm::inverse(viewMatrix)[3]);
    const uint32_t sceneVolumeOffset = offset;

    offset = buildVolumeRuns(drawSlots, offset, 0, m_volumeSurfacesToRender.size(), &camera,
                             { VolumeFilter::all, lists.viewMask }, lists.volumeRuns, &eye);
    sortRunsFrontToBack(m_drawItems, sceneVolumeOffset, lists.volumeRuns, m_runOrderScratch);

    // The first rendered view's list, after its view mask
    if (countsDrawn)
    {
      m_volumeChunkCounts.drawn = 0;

      for (const DrawRun& run : lists.volumeRuns)
      {
        m_volumeChunkCounts.drawn += run.instanceCount;
      }
    }

    return offset;
  }

  uint32_t Renderer3D::buildVolumeRuns(std::span<uint32_t> drawSlots,
                                       const uint32_t offset,
                                       const size_t firstDraw,
                                       const size_t drawCount,
                                       const Frustum* frustum,
                                       const VolumeSelection selection,
                                       std::vector<DrawRun>& runs,
                                       const glm::vec3* eye)
  {
    m_drawItems.clear();
    runs.clear();

    const auto addChunk = [&](const size_t drawIndex, const uint32_t chunkIndex) {
      const VolumeSurfaceDraw& draw = getVolumeDraw(drawIndex);

      if (!isSelected(draw, selection))
      {
        return;
      }

      const VolumeChunk& chunk = m_volumeChunks[chunkIndex];

      if (frustum && !frustum->intersects(chunk.worldBounds))
      {
        return;
      }

      float distance = 0.0f;

      if (eye)
      {
        // To the nearest point of the bounds, so a large chunk the camera is in or beside comes first
        const glm::vec3 toBounds = glm::clamp(*eye, chunk.worldBounds.min, chunk.worldBounds.max) - *eye;
        distance = glm::dot(toBounds, toBounds);
      }

      m_drawItems.push_back({ .maskValue = draw.maskValue, .slot = m_volumeDrawChunks[drawIndex].slot,
                              .mesh = chunk.mesh, .distance = distance, .palette = draw.surface->getPalette() });
    };

    if (firstDraw == 0 && drawCount == m_volumeSurfacesToRender.size())
    {
      // The submitted surfaces, the range every list but the outlines' takes: in the frame's presorted order, so the
      // list arrives sorted
      for (const VolumeChunkRef& ref : m_volumeChunkOrder)
      {
        addChunk(ref.draw, ref.chunk);
      }
    }
    else
    {
      for (size_t i = firstDraw; i < firstDraw + drawCount; ++i)
      {
        const VolumeDrawChunks& chunks = m_volumeDrawChunks[i];

        for (uint32_t c = chunks.firstChunk; c < chunks.firstChunk + chunks.chunkCount; ++c)
        {
          addChunk(i, c);
        }
      }
    }

    return buildDrawRuns(m_drawItems, drawSlots, offset, runs);
  }

  bool Renderer3D::isSelected(const VolumeSurfaceDraw& draw,
                              const VolumeSelection& selection)
  {
    switch (selection.filter)
    {
      case VolumeFilter::castsShadows:
        // The view here is the light's mask
        return volumeShadowsLight(draw.surface->castsShadows(), draw.viewMask, selection.view);
      case VolumeFilter::pickable:
        return draw.pickId != 0 && draw.viewMask.includes(selection.view);
      case VolumeFilter::all:
        break;
    }

    return draw.viewMask.includes(selection.view);
  }

  void Renderer3D::sortDrawCandidates()
  {
    // Every slot of the frame is marked by now
    m_slotChanges.take();

    // The scene entries as a list keyed by model alone (no material, no mask value) sorts them
    m_shadowOrder.update(m_submitted.getInScene(), m_slotChanges,
                         [this](const uint32_t slot) { return makeDrawItem(slot, false, 0); }, m_orderScratch);

    sortPipelineOrders();

    sortVolumeChunks();
  }

  void Renderer3D::sortPipelineOrders()
  {
    const std::span<const uint32_t> parameterIndices = m_submitted.getParameterIndices();

    const auto makeItem = [this, parameterIndices](const uint32_t slot) {
      DrawItem item = makeDrawItem(slot, true, 0);
      item.parameters = parameterIndices[slot];

      return item;
    };

    for (const auto& [pipelineType, slots] : m_submitted.getPipelineSlots())
    {
      m_pipelineOrders[pipelineType].update(slots, parameterIndices, m_slotChanges, makeItem, m_orderScratch);
    }
  }

  void Renderer3D::sortVolumeChunks()
  {
    // The submitted surfaces' chunks, keyed as buildVolumeRuns keys them (mask value, mesh, slot). Each key is built
    // once, beside its chunk, rather than two per comparison.
    m_volumeChunkOrder.clear();
    m_volumeChunkItems.clear();

    for (uint32_t i = 0; i < m_volumeSurfacesToRender.size(); ++i)
    {
      const VolumeDrawChunks& chunks = m_volumeDrawChunks[i];
      const uint32_t maskValue = getVolumeDraw(i).maskValue;

      for (uint32_t c = chunks.firstChunk; c < chunks.firstChunk + chunks.chunkCount; ++c)
      {
        m_volumeChunkItems.push_back({ DrawItem { nullptr, nullptr, maskValue, chunks.slot, m_volumeChunks[c].mesh },
                                       VolumeChunkRef { i, c } });
      }
    }

    const auto chunkBefore = [](const std::pair<DrawItem, VolumeChunkRef>& a,
                                const std::pair<DrawItem, VolumeChunkRef>& b)
    {
      return drawsBefore(a.first, b.first);
    };

    if (!std::ranges::is_sorted(m_volumeChunkItems, chunkBefore))
    {
      std::ranges::sort(m_volumeChunkItems, chunkBefore);
    }

    for (const auto& [item, ref] : m_volumeChunkItems)
    {
      m_volumeChunkOrder.push_back(ref);
    }
  }

  DrawItem Renderer3D::makeDrawItem(const uint32_t slot,
                                    const bool byMaterial,
                                    const uint32_t maskValue) const
  {
    const SlotKey& key = m_slotKeys[slot];

    // A cut-out draw samples its material in every pass, so the lists keyed by model alone split it by material too
    const Material* material = byMaterial || (key.variant & s_alphaCutoutVariantBit) != 0 ? key.material : nullptr;

    return { .model = key.model, .material = material, .maskValue = maskValue, .slot = slot,
             .level = key.level, .variant = key.variant };
  }

  void Renderer3D::addVisibleDrawItem(const Frustum& frustum,
                                      const uint32_t slot,
                                      const bool byMaterial,
                                      const uint32_t maskValue)
  {
    if (frustum.intersects(m_slotBounds[slot]))
    {
      m_drawItems.push_back(makeDrawItem(slot, byMaterial, maskValue));
    }
  }

  uint32_t Renderer3D::buildShadowRuns(std::span<uint32_t> drawSlots,
                                       const uint32_t currentFrame,
                                       const LightingManager& lightingManager)
  {
    const ShadowQuality quality = lightingManager.getShadowQuality();

    // The order LightingManager draws the lists in
    const auto& pointLights = lightingManager.getShadowedPointLights();
    const auto& spotLights = lightingManager.getShadowedSpotLights();

    m_keptShadows.begin(currentFrame, m_objectTable->getDrawSlotsGeneration(currentFrame), drawSlots,
                        pointLights.size(), spotLights.size());

    const SlotOrder& order = m_shadowOrder.get();
    const ShadowCasters casters { order.getSlots(), order.getGroups(), m_slotBounds, m_casterViewMasks, m_slotChanges };
    const std::shared_ptr<JobPool> pool = m_assetManager->getJobPool();
    const auto parallel = [&pool](const uint32_t count, auto&& body) {
      parallelRanges(pool.get(), count, s_shadowCasterGrain, body);
    };

    for (size_t map = 0; map < pointLights.size(); ++map)
    {
      const PointLight& light = *pointLights[map];

      // The matrices the shadow vertex shader multiplies by
      m_keptShadows.add(pointShadowKey(light.getPosition(), light.getEffectiveShadowRange(),
                                       light.getLightViewProjectionMatrices(),
                                       lightingManager.getShadowViewMask(LightType::pointLight, map), quality),
                        casters, parallel);
    }

    for (size_t map = 0; map < spotLights.size(); ++map)
    {
      const SpotLight& light = *spotLights[map];

      m_keptShadows.add(spotShadowKey(light.getPosition(), light.getEffectiveShadowRange(),
                                      light.getLightViewProjectionMatrix(), light.getConeAngle(),
                                      lightingManager.getShadowViewMask(LightType::spotLight, map), quality),
                        casters, parallel);
    }

    return buildShadowVolumeRuns(drawSlots, m_keptShadows.finish());
  }

  uint32_t Renderer3D::buildShadowVolumeRuns(std::span<uint32_t> drawSlots,
                                             uint32_t offset)
  {
    const size_t pointLists = m_keptShadows.getPointLists().size();
    const size_t spotLists = m_keptShadows.getSpotLists().size();

    // Never shrunk, so that their storage is reused
    m_volumePointShadowFaceRuns.resize(std::max(m_volumePointShadowFaceRuns.size(), pointLists));
    m_volumeSpotShadowRuns.resize(std::max(m_volumeSpotShadowRuns.size(), spotLists));

    // The point lights' faces, six a map, then the spot lights
    for (size_t list = 0; list < pointLists + spotLists; ++list)
    {
      const bool point = list < pointLists;
      const ShadowListKey& key = point ? m_keptShadows.getPointKey(list / 6)
                                       : m_keptShadows.getSpotKey(list - pointLists);
      std::vector<DrawRun>& runs = point ? m_volumePointShadowFaceRuns[list]
                                         : m_volumeSpotShadowRuns[list - pointLists];

      // A point light face's far plane keeps the chunks it draws within the shadow range's cube
      const Frustum frustum = Frustum::fromViewProjection(key.viewProjections[point ? list % 6 : 0]);

      offset = buildVolumeRuns(drawSlots, offset, 0, m_volumeSurfacesToRender.size(), &frustum,
                               { VolumeFilter::castsShadows, key.lightMask }, runs);
    }

    return offset;
  }

  AABB Renderer3D::computeCasterBounds(const ViewMask lightMask) const
  {
    // Every slot in the scene casts into a light that leaves no view out, which the blocks already hold joined
    AABB casterBounds = lightMask == ViewMask::all() ? m_slotBlocks.getSceneBounds() : maskedCasterBounds(lightMask);

    for (size_t i = 0; i < m_volumeSurfacesToRender.size(); ++i)
    {
      if (!isSelected(getVolumeDraw(i), { VolumeFilter::castsShadows, lightMask }))
      {
        continue;
      }

      const VolumeDrawChunks& chunks = m_volumeDrawChunks[i];

      for (uint32_t c = chunks.firstChunk; c < chunks.firstChunk + chunks.chunkCount; ++c)
      {
        const AABB& bounds = m_volumeChunks[c].worldBounds;

        if (!bounds.isEmpty())
        {
          casterBounds.expand(bounds.min);
          casterBounds.expand(bounds.max);
        }
      }
    }

    return casterBounds;
  }

  AABB Renderer3D::maskedCasterBounds(const ViewMask lightMask) const
  {
    AABB casterBounds;

    for (const uint32_t slot : m_shadowOrder.get().getSlots())
    {
      const AABB& bounds = m_slotBounds[slot];

      if (castsInto(slot, lightMask) && !bounds.isEmpty())
      {
        casterBounds.expand(bounds.min);
        casterBounds.expand(bounds.max);
      }
    }

    return casterBounds;
  }

  uint32_t Renderer3D::buildDirectionalShadowRuns(std::span<uint32_t> drawSlots,
                                                  uint32_t offset,
                                                  const RenderInfo& view,
                                                  const AABB& casterBounds,
                                                  const LightingManager& lightingManager,
                                                  ViewDrawLists& lists)
  {
    lists.directionalCascades.clear();
    lists.directionalShadowCount = 0;

    const std::shared_ptr<JobPool> pool = m_assetManager->getJobPool();
    const float minCasterTexels = lightingManager.getShadowQuality().minCasterTexels;

    const CascadeCamera cascadeCamera = cascadeCameraOf(view);

    // The order is the one LightingManager draws the lists in
    const auto& directionalLights = lightingManager.getShadowedDirectionalLights();

    for (size_t map = 0; map < directionalLights.size(); ++map)
    {
      const ViewMask lightMask = lightingManager.getShadowViewMask(LightType::directionalLight, map);

      // A view the light does not light draws it no cascades. A light every caster shadows fits the bounds of all.
      const DirectionalCascades& fitted = lists.directionalCascades.emplace_back(
        !lightMask.includes(view.viewMask) ? DirectionalCascades{} :
          directionalLights[map]->fitCascades(cascadeCamera, view.farPlane,
                                              lightMask == ViewMask::all() ? casterBounds
                                                                           : computeCasterBounds(lightMask)));

      // s_maxShadowCascades lists per light, so that cascade c of a light is entry light * s_maxShadowCascades + c
      while (lists.directionalShadowRuns.size() < lists.directionalShadowCount + s_maxShadowCascades)
      {
        lists.directionalShadowRuns.emplace_back();
        lists.volumeDirectionalShadowRuns.emplace_back();
      }

      for (uint32_t cascade = 0; cascade < s_maxShadowCascades; ++cascade)
      {
        std::vector<DrawRun>& volumeRuns = lists.volumeDirectionalShadowRuns[lists.directionalShadowCount];
        std::vector<DrawRun>& runs = lists.directionalShadowRuns[lists.directionalShadowCount++];
        runs.clear();
        volumeRuns.clear();

        if (cascade >= fitted.count)
        {
          continue;
        }

        // The matrix the shadow vertex shader multiplies by
        const Frustum cascadeFrustum = Frustum::fromViewProjection(fitted.cascades[cascade].viewProjection);
        const float texelSize = fitted.cascades[cascade].texelSize;

        const auto casts = [&](const uint32_t slot) {
          const AABB& bounds = m_slotBounds[slot];

          return castsInto(slot, lightMask) && cascadeFrustum.intersects(bounds) &&
                 !isSmallShadowCaster(bounds, texelSize, minCasterTexels);
        };

        if (m_slotBlocks.mayTouch(cascadeFrustum))
        {
          offset = m_shadowOrder.get().cut(casts, cullRanges(pool.get()), m_candidateVisible, drawSlots, offset, runs);
        }

        offset = buildVolumeRuns(drawSlots, offset, 0, m_volumeSurfacesToRender.size(), &cascadeFrustum,
                                 { VolumeFilter::castsShadows, lightMask }, volumeRuns);
      }
    }

    return offset;
  }

  uint32_t Renderer3D::buildPipelineRuns(std::span<uint32_t> drawSlots,
                                         uint32_t offset,
                                         const Frustum& camera,
                                         ViewDrawLists& lists)
  {
    const std::shared_ptr<JobPool> pool = m_assetManager->getJobPool();
    const std::span<const ViewMask> viewMasks = m_submitted.getViewMasks();

    const bool anyInView = m_slotBlocks.mayTouch(camera);

    for (const auto& [pipelineType, _] : m_submitted.getPipelineSlots())
    {
      std::vector<DrawRun>& runs = lists.pipelineRuns[pipelineType];
      runs.clear();

      const bool culled = cullsByBounds(pipelineType);

      if (culled && !anyInView)
      {
        continue;
      }

      const auto visible = [&](const uint32_t slot) {
        return viewMasks[slot].includes(lists.viewMask) && (!culled || camera.intersects(m_slotBounds[slot]));
      };

      offset = m_pipelineOrders.at(pipelineType).get().cut(visible, cullRanges(pool.get()), m_candidateVisible,
                                                           drawSlots, offset, runs);
    }

    return offset;
  }

  uint32_t Renderer3D::buildPickRuns(std::span<uint32_t> drawSlots,
                                     uint32_t offset,
                                     const Frustum& camera,
                                     const ViewMask view)
  {
    m_pickRuns.clear();
    m_pickAlphaTestedRuns.clear();

    for (const bool alphaTested : { false, true })
    {
      m_drawItems.clear();

      addPickCandidates(camera, view, alphaTested);

      // The model itself, whose triangles PickResult numbers, or the finest level there is of it. The pass has a depth
      // buffer of its own.
      for (DrawItem& item : m_drawItems)
      {
        item.level = 0;
      }

      offset = buildDrawRuns(m_drawItems, drawSlots, offset, alphaTested ? m_pickAlphaTestedRuns : m_pickRuns);
    }

    return offset;
  }

  void Renderer3D::addPickCandidates(const Frustum& camera,
                                     const ViewMask view,
                                     const bool alphaTested)
  {
    const std::span<const uint32_t> slots = m_mousePicker->m_picks.getSlots();

    for (uint32_t i = 0; i < slots.size(); ++i)
    {
      const uint32_t slot = slots[i];

      // Volume surfaces have no table slot of a render object; their pick runs are built from the submissions
      if (slot == PickList::s_noSlot || !m_submitted.getViewMasks()[slot].includes(view) ||
          ((m_slotKeys[slot].variant & s_alphaCutoutVariantBit) != 0) != alphaTested ||
          !camera.intersects(m_slotBounds[slot]))
      {
        continue;
      }

      m_drawItems.push_back(makeDrawItem(slot, alphaTested, 0));

      RenderObject* object = m_submitted.getObjects()[slot];
      const uint32_t level = pickedLevel(object->getModel()->getFinestResidentLevel());

      m_mousePicker->m_candidates.push_back({ i + 1, object->weak_from_this().lock(), nullptr, level,
                                              object->getRiggedObject() });
    }
  }

  AlphaCutout Renderer3D::outlineAlphaCutout(const RenderObject* object) const
  {
    const auto found = std::ranges::lower_bound(m_alphaCutoutObjects, object, {},
                                                &std::pair<const RenderObject*, AlphaCutout>::first);

    return found != m_alphaCutoutObjects.end() && found->first == object ? found->second : AlphaCutout{};
  }

  uint32_t Renderer3D::buildOutlineRuns(std::span<uint32_t> drawSlots,
                                        uint32_t offset,
                                        const Frustum& camera,
                                        ViewDrawLists& lists)
  {
    lists.outlineRuns.clear();
    lists.outlineAlphaTestedRuns.clear();

    // The outlines' table entries follow the render submissions'
    const auto firstSlot = static_cast<uint32_t>(m_submitted.getObjects().size());

    for (const bool alphaTested : { false, true })
    {
      m_drawItems.clear();

      for (uint32_t i = 0; i < m_outlineObjects.size(); ++i)
      {
        const OutlineObject& outline = m_outlineObjects[i];

        if (outline.viewMask.includes(lists.viewMask) &&
            (outlineAlphaCutout(outline.object.get()).cutoff > 0.0f) == alphaTested)
        {
          addVisibleDrawItem(camera, firstSlot + i, alphaTested, outline.maskValue);
        }
      }

      offset = buildDrawRuns(m_drawItems, drawSlots, offset, alphaTested ? lists.outlineAlphaTestedRuns : lists.outlineRuns);
    }

    return offset;
  }

  bool Renderer3D::isMousePickingActive() const
  {
    return m_mousePicker->isPicking();
  }

  void Renderer3D::updateMousePickingHover() const
  {
    m_mousePicker->updateCanMousePick();
  }

  void Renderer3D::renderMousePicking(const RenderInfo* renderInfo,
                                      const std::shared_ptr<PipelineManager>& pipelineManager) const
  {
    m_mousePicker->render(renderInfo, pipelineManager,
                          m_sceneDescriptorSet->getDescriptorSet(renderInfo->currentFrame), m_pickRuns, m_pickAlphaTestedRuns,
                          m_volumePickRuns);
  }

  void Renderer3D::recordMousePickingReadback(const std::shared_ptr<CommandBuffer>& commandBuffer,
                                              const vk::Image image,
                                              const uint32_t currentFrame) const
  {
    m_mousePicker->recordReadback(commandBuffer, image, currentFrame);
  }

  void Renderer3D::resolveMousePicking(const uint32_t currentFrame) const
  {
    m_mousePicker->resolveReadback(currentFrame);
  }

  bool Renderer3D::hasOutlines() const
  {
    return !m_outlineObjects.empty() || !m_volumeOutlines.empty();
  }

  void Renderer3D::renderOutlineMask(const RenderInfo* renderInfo,
                                     const std::shared_ptr<PipelineManager>& pipelineManager,
                                     const size_t viewIndex) const
  {
    const ViewDrawLists& lists = m_viewLists[viewIndex];

    // There is no depth test, so the outline of an object shows through whatever is in front of it. The runs are
    // sorted by mask value, which is pushed whenever it changes. Only the alpha-tested variant samples a texture, so
    // only it binds materials.
    const auto drawRuns = [&](const std::span<const DrawRun> runs,
                              const PipelineType pipelineType,
                              const bool alphaTested)
    {
      if (runs.empty())
      {
        return;
      }

      pipelineManager->bindGraphicsPipeline(renderInfo->commandBuffer, pipelineType);

      pipelineManager->bindGraphicsPipelineDescriptorSet(
        renderInfo->commandBuffer,
        pipelineType,
        m_sceneDescriptorSet->getDescriptorSet(renderInfo->currentFrame),
        0
      );

      uint32_t pushedMaskValue = 0;
      const Material* boundMaterial = nullptr;

      for (const DrawRun& run : runs)
      {
        if (run.maskValue != pushedMaskValue)
        {
          pushedMaskValue = run.maskValue;

          pipelineManager->pushGraphicsPipelineConstants<uint32_t>(
            renderInfo->commandBuffer,
            pipelineType,
            vk::ShaderStageFlagBits::eFragment,
            0,
            pushedMaskValue
          );
        }

        if (alphaTested && run.material != boundMaterial)
        {
          boundMaterial = run.material;

          pipelineManager->bindGraphicsPipelineDescriptorSet(
            renderInfo->commandBuffer,
            pipelineType,
            boundMaterial->getDescriptorSet(renderInfo->currentFrame),
            1
          );
        }

        run.model->draw(renderInfo->commandBuffer, run.firstInstance, run.instanceCount, run.level);
      }
    };

    drawRuns(lists.outlineRuns, PipelineType::outlineMask, false);
    drawRuns(lists.outlineAlphaTestedRuns, PipelineType::outlineMaskAlphaTested, true);

    if (lists.volumeOutlineRuns.empty())
    {
      return;
    }

    pipelineManager->bindGraphicsPipeline(renderInfo->commandBuffer, PipelineType::volumeSurfaceOutlineMask);

    pipelineManager->bindGraphicsPipelineDescriptorSet(
      renderInfo->commandBuffer,
      PipelineType::volumeSurfaceOutlineMask,
      m_sceneDescriptorSet->getDescriptorSet(renderInfo->currentFrame),
      0
    );

    // Pushed again after the bind, since the pipeline is a different one
    uint32_t pushedMaskValue = 0;

    for (const DrawRun& run : lists.volumeOutlineRuns)
    {
      if (run.maskValue != pushedMaskValue)
      {
        pushedMaskValue = run.maskValue;

        pipelineManager->pushGraphicsPipelineConstants<uint32_t>(
          renderInfo->commandBuffer,
          PipelineType::volumeSurfaceOutlineMask,
          vk::ShaderStageFlagBits::eFragment,
          0,
          pushedMaskValue
        );
      }

      run.mesh->draw(renderInfo->commandBuffer, run.firstInstance, run.instanceCount);
    }
  }

  void Renderer3D::renderOutlines(const RenderInfo* renderInfo,
                                  const std::shared_ptr<PipelineManager>& pipelineManager,
                                  const vk::DescriptorSet maskDescriptorSet) const
  {
    pipelineManager->bindGraphicsPipeline(renderInfo->commandBuffer, PipelineType::outline);

    pipelineManager->bindGraphicsPipelineDescriptorSet(renderInfo->commandBuffer, PipelineType::outline, maskDescriptorSet, 0);

    pipelineManager->bindGraphicsPipelineDescriptorSet(
      renderInfo->commandBuffer,
      PipelineType::outline,
      m_outlineColorsDescriptorSet->getDescriptorSet(renderInfo->currentFrame),
      1
    );

    pipelineManager->pushGraphicsPipelineConstants<int32_t>(
      renderInfo->commandBuffer,
      PipelineType::outline,
      vk::ShaderStageFlagBits::eFragment,
      0,
      std::max(1, static_cast<int32_t>(std::lround(m_outlineWidth * renderInfo->pixelScale)))
    );

    renderInfo->commandBuffer->draw(3, 1, 0, 0);
  }

  void Renderer3D::renderSky(const RenderInfo* renderInfo,
                             const std::shared_ptr<PipelineManager>& pipelineManager) const
  {
    struct SkyPushConstant {
      glm::mat4 viewInverse;
      glm::mat4 projInverse;
    };

    pipelineManager->bindGraphicsPipeline(renderInfo->commandBuffer, PipelineType::sky);

    pipelineManager->bindGraphicsPipelineDescriptorSet(
      renderInfo->commandBuffer, PipelineType::sky, m_sceneDescriptorSet->getDescriptorSet(renderInfo->currentFrame), 0);

    pipelineManager->pushGraphicsPipelineConstants<SkyPushConstant>(
      renderInfo->commandBuffer,
      PipelineType::sky,
      vk::ShaderStageFlagBits::eFragment,
      0,
      SkyPushConstant {
        .viewInverse = glm::inverse(renderInfo->viewMatrix),
        .projInverse = glm::inverse(renderInfo->getJitteredProjectionMatrix())
      }
    );

    renderInfo->commandBuffer->draw(3, 1, 0, 0);
  }

  bool Renderer3D::drawsWithLightTiles(const size_t viewIndex) const
  {
    if (!m_swordfernsToRender.empty())
    {
      return true;
    }

    const ViewDrawLists& lists = m_viewLists[viewIndex];

    return !lists.volumeRuns.empty() || std::ranges::any_of(lists.pipelineRuns, [](const auto& entry) {
      return !entry.second.empty() && readsLightTiles(entry.first);
    });
  }

  void Renderer3D::render(const RenderInfo* renderInfo,
                          const std::shared_ptr<PipelineManager>& pipelineManager,
                          const std::shared_ptr<LightingManager>& lightingManager,
                          const size_t viewIndex,
                          const vk::DescriptorSet gbufferSet) const
  {
    const ViewDrawLists& lists = m_viewLists[viewIndex];

    // First, since it writes depth without testing it
    if (renderInfo->deferred && hasGBufferDraws(lists))
    {
      renderDeferredLighting(renderInfo, pipelineManager, lightingManager, gbufferSet);
    }

    renderRenderObjectsByPipeline(renderInfo, pipelineManager, lightingManager, lists);

    if (!renderInfo->deferred)
    {
      renderVolumeSurfaces(renderInfo, pipelineManager, lightingManager, lists);
    }

    pipelineManager->renderSwordfernPipeline(renderInfo, m_swordfernsToRender, m_foliageTime);
  }

  void Renderer3D::renderBlended(const RenderInfo* renderInfo,
                                 const std::shared_ptr<PipelineManager>& pipelineManager) const
  {
    // Smoke isn't in the acceleration structure; over a trace it blends, occluded by the traced depth
    renderSmokeSystems(renderInfo, pipelineManager);

    // Likewise particles: drawn depth tested over the trace
    renderParticleSystems(renderInfo, pipelineManager);

    renderLinesAndGrid(renderInfo, pipelineManager);
  }

  bool Renderer3D::hasGBufferDraws(const ViewDrawLists& lists)
  {
    return !lists.volumeRuns.empty() || std::ranges::any_of(lists.pipelineRuns, [](const auto& entry) {
      return !entry.second.empty() && gbufferPipelineFor(entry.first).has_value();
    });
  }

  void Renderer3D::renderDeferredLighting(const RenderInfo* renderInfo,
                                          const std::shared_ptr<PipelineManager>& pipelineManager,
                                          const std::shared_ptr<LightingManager>& lightingManager,
                                          const vk::DescriptorSet gbufferSet) const
  {
    constexpr auto pipelineType = PipelineType::deferredLighting;
    const auto& commandBuffer = renderInfo->commandBuffer;
    const GpuProfileScope lightingScope(*commandBuffer, "Deferred lighting");

    pipelineManager->bindGraphicsPipeline(commandBuffer, pipelineType);

    pipelineManager->bindGraphicsPipelineDescriptorSet(commandBuffer, pipelineType, gbufferSet, 0);

    pipelineManager->bindGraphicsPipelineDescriptorSet(
      commandBuffer,
      pipelineType,
      lightingManager->getLightingDescriptorSet()->getDescriptorSet(renderInfo->currentFrame),
      1
    );

    // The jittered projection, which rasterized the G-buffer
    const DeferredLightingPush push = makeDeferredLightingPush(renderInfo->getJitteredProjectionMatrix(),
                                                               renderInfo->viewMatrix, renderInfo->extent.width,
                                                               renderInfo->extent.height);

    pipelineManager->pushGraphicsPipelineConstants(commandBuffer, pipelineType, vk::ShaderStageFlagBits::eFragment, 0,
                                                   push);

    commandBuffer->draw(3, 1, 0, 0);
  }

  void Renderer3D::renderVelocity(const RenderInfo* renderInfo,
                                  const std::shared_ptr<PipelineManager>& pipelineManager,
                                  const size_t viewIndex) const
  {
    const ViewDrawLists& lists = m_viewLists[viewIndex];

    for (const auto& [pipelineType, runs] : lists.pipelineRuns)
    {
      const std::optional<VelocityVariant> variant = velocityPassPipelineFor(pipelineType, renderInfo->gbuffer);

      if (!runs.empty() && variant)
      {
        renderPrepassRuns(renderInfo, pipelineManager, pipelineType, *variant, runs);
      }
    }

    if (const auto variant = velocityPassPipelineFor(PipelineType::volumeSurface, renderInfo->gbuffer))
    {
      renderPrepassVolumeSurfaces(renderInfo, pipelineManager, variant->type, lists);
    }

    pipelineManager->renderSwordfernVelocity(renderInfo, m_swordfernsToRender,
                                             m_velocityDescriptorSet->getDescriptorSet(renderInfo->currentFrame),
                                             m_foliageTime, m_previousFoliageTime);
  }

  void Renderer3D::renderGBuffer(const RenderInfo* renderInfo,
                                 const std::shared_ptr<PipelineManager>& pipelineManager,
                                 const size_t viewIndex) const
  {
    const ViewDrawLists& lists = m_viewLists[viewIndex];

    for (const auto& [pipelineType, runs] : lists.pipelineRuns)
    {
      std::optional<PipelineType> gbufferType = gbufferPipelineFor(pipelineType);

      // A ray query shaded view reads each object's reflectivity from the G-buffer too
      if (renderInfo->rayPath == RayTracedPath::rayQueryGBuffer && gbufferType == PipelineType::gbufferObject)
      {
        gbufferType = PipelineType::gbufferObjectTraced;
      }

      if (!runs.empty() && gbufferType)
      {
        renderPrepassRuns(renderInfo, pipelineManager, pipelineType, { *gbufferType }, runs);
      }
    }

    if (const auto volumeType = gbufferPipelineFor(PipelineType::volumeSurface))
    {
      renderPrepassVolumeSurfaces(renderInfo, pipelineManager, *volumeType, lists);
    }
  }

  void Renderer3D::renderPrepassRuns(const RenderInfo* renderInfo,
                                     const std::shared_ptr<PipelineManager>& pipelineManager,
                                     const PipelineType pipelineType,
                                     const VelocityVariant& variant,
                                     const std::vector<DrawRun>& runs) const
  {
    const auto& commandBuffer = renderInfo->commandBuffer;
    const PipelineType velocityType = variant.type;
    PipelineVariant bound = variantOf(runs.front());

    pipelineManager->bindGraphicsPipeline(commandBuffer, velocityType, bound);

    pipelineManager->bindGraphicsPipelineDescriptorSet(
      commandBuffer, velocityType, m_sceneDescriptorSet->getDescriptorSet(renderInfo->currentFrame), 0);

    pipelineManager->bindGraphicsPipelineDescriptorSet(
      commandBuffer, velocityType, m_velocityDescriptorSet->getDescriptorSet(renderInfo->currentFrame), 2);

    // The textured plane and cut-out draws read their material for the alpha cutout, the G-buffer for the colors
    const bool readsMaterial = velocityType == PipelineType::velocityTexturedPlane
                               || velocityType == PipelineType::gbufferObject
                               || velocityType == PipelineType::gbufferObjectTraced;
    const Material* boundMaterial = nullptr;
    std::optional<uint32_t> pushedParameters;

    for (const DrawRun& run : runs)
    {
      pipelineManager->bindVariant(commandBuffer, velocityType, variantOf(run), bound);

      // Only a variant whose layout has the range (the curtains', whose vertex shader reads them) gets the constants
      if (variant.pushesConstants && run.parameters != pushedParameters)
      {
        pushedParameters = run.parameters;
        pushParameters(pipelineManager, renderInfo, pipelineType, velocityType, run.parameters);
      }

      if ((readsMaterial || variantOf(run).alphaCutout) && run.material != boundMaterial)
      {
        boundMaterial = run.material;

        pipelineManager->bindGraphicsPipelineDescriptorSet(
          commandBuffer, velocityType, boundMaterial->getDescriptorSet(renderInfo->currentFrame), 1);
      }

      run.model->draw(commandBuffer, run.firstInstance, run.instanceCount, run.level);
    }
  }

  void Renderer3D::renderPrepassVolumeSurfaces(const RenderInfo* renderInfo,
                                               const std::shared_ptr<PipelineManager>& pipelineManager,
                                               const PipelineType prepassType,
                                               const ViewDrawLists& lists) const
  {
    if (lists.volumeRuns.empty())
    {
      return;
    }

    const auto& commandBuffer = renderInfo->commandBuffer;

    pipelineManager->bindGraphicsPipeline(commandBuffer, prepassType);

    pipelineManager->bindGraphicsPipelineDescriptorSet(
      commandBuffer, prepassType, m_sceneDescriptorSet->getDescriptorSet(renderInfo->currentFrame), 0);

    pipelineManager->bindGraphicsPipelineDescriptorSet(
      commandBuffer, prepassType, m_velocityDescriptorSet->getDescriptorSet(renderInfo->currentFrame), 2);

    // Set 1 is the surface's palette, which the G-buffer samples and the velocity pipeline does not declare as such
    const bool readsPalette = prepassType == PipelineType::gbufferVolumeSurface;
    const VolumePalette* boundPalette = nullptr;

    for (const DrawRun& run : lists.volumeRuns)
    {
      if (readsPalette && run.palette != boundPalette)
      {
        boundPalette = run.palette;

        pipelineManager->bindGraphicsPipelineDescriptorSet(
          commandBuffer, prepassType, boundPalette->getDescriptorSet(renderInfo->currentFrame), 1);
      }

      run.mesh->draw(commandBuffer, run.firstInstance, run.instanceCount);
    }
  }

  void Renderer3D::renderViewOnly(const RenderInfo* renderInfo,
                                  const std::shared_ptr<PipelineManager>& pipelineManager,
                                  const std::shared_ptr<LightingManager>& lightingManager,
                                  const size_t viewIndex) const
  {
    const ViewDrawLists& lists = m_viewLists[viewIndex];

    for (const auto& [pipelineType, runs] : lists.pipelineRuns)
    {
      if (runs.empty() || !isViewOnlyPipeline(pipelineType))
      {
        continue;
      }

      renderRenderObjects(pipelineManager, lightingManager, renderInfo, pipelineType, runs);
    }
  }

  void Renderer3D::buildLineBatches()
  {
    m_lineBatches = m_linesToRender;
    for (const auto& [line, depth, _] : m_timedLines)
    {
      m_lineBatches[static_cast<size_t>(depth)].push_back(line);
    }

    for (size_t mode = 0; mode < s_debugDepthModeCount; ++mode)
    {
      m_lineViewMasks[mode] = ViewMask::none();

      for (const LineInstance& line : m_lineBatches[mode])
      {
        m_lineViewMasks[mode] |= ViewMask::fromBits(line.viewMask);
      }
    }
  }

  void Renderer3D::renderLinesAndGrid(const RenderInfo* renderInfo,
                                      const std::shared_ptr<PipelineManager>& pipelineManager) const
  {
    pipelineManager->renderLinePipeline(renderInfo);

    if (showsGrid(*renderInfo))
    {
      renderGrid(pipelineManager, renderInfo);
    }
  }

  void Renderer3D::renderOnTopLines(const RenderInfo* renderInfo,
                                    const std::shared_ptr<PipelineManager>& pipelineManager) const
  {
    pipelineManager->renderOnTopLinePipeline(renderInfo);
  }

  void Renderer3D::setLevelOfDetail(const LevelOfDetail& levelOfDetail)
  {
    m_levelOfDetail = levelOfDetail;

    m_assetManager->setModelLodsEnabled(levelOfDetail.isEnabled());
  }

  void Renderer3D::setPoseUpdateRate(const PoseUpdateRate& rate)
  {
    m_poseUpdateRate = rate;
  }

  const PoseUpdateRate& Renderer3D::getPoseUpdateRate() const
  {
    return m_poseUpdateRate;
  }

  const LevelOfDetail& Renderer3D::getLevelOfDetail() const
  {
    return m_levelOfDetail;
  }

  void Renderer3D::setStaticShadowCasterMerging(const bool merges) const
  {
    if (m_rayTracer)
    {
      m_rayTracer->setStaticShadowCasterMerging(merges);
    }
  }

  bool Renderer3D::prepareRayTracing(const RenderInfo* renderInfo,
                                     const std::shared_ptr<PipelineManager>& pipelineManager)
  {
    gatherTracedVolumeChunks();

    updateTracedInputs();

    m_skinTracer->record(*renderInfo->commandBuffer, m_keptRigs);

    return m_rayTracer->prepare(
      renderInfo,
      pipelineManager,
      TracedObjects {
        .objects = m_submitted.getTracedObjects(),
        .instanceMasks = m_tracedInputs.getInstanceMasks(),
        .alphaCutoffs = m_tracedInputs.getAlphaCutoffs(),
        .version = m_tracedInputs.getVersion(),
        .whole = m_tracedInputs.isWhole(),
        .changed = m_tracedInputs.getChanged(),
        .scrolled = m_tracedInputs.getScrolled()
      },
      m_cloudToRender,
      m_tracedVolumeChunks,
      FoliageSubmissions {
        .swordferns = m_swordfernsToRender,
        .time = m_foliageTime
      }
    );
  }

  void Renderer3D::updateTracedInputs()
  {
    const TracedInputs::Frame frame {
      .tracedIndices = m_submitted.getTracedIndices(),
      .viewMasks = m_submitted.getTracedViewMasks(),
      .keptTraced = m_submitted.getKeptTracedCount(),
      .rebuilds = m_submitted.getRebuildCount(),
      .classes = m_rayViewClasses.getAnswerRevision(),
      .widened = m_submitted.hasWidenedKeptViews()
    };

    m_tracedInputs.update(frame,
      [this](const ViewMask mask) {
        return m_rayViewClasses.getVisibility(mask) | m_rayViewClasses.getCasterBits(mask);
      },
      [this](const size_t object) { return tracedAlphaCutoff(object); });
  }

  vk::DescriptorSet Renderer3D::getRayTracingDescriptorSet(const uint32_t currentFrame) const
  {
    return m_rayTracer->getDescriptorSet(currentFrame);
  }

  float Renderer3D::tracedAlphaCutoff(const size_t object) const
  {
    return appliedAlphaCutoff(m_submitted.getTracedPipelineTypes()[object],
                              m_submitted.getTracedObjects()[object]->getAlphaCutoff());
  }

  void Renderer3D::summarizeTracedObjects()
  {
    m_tracedSummary.update(m_submitted, TraceFeatures::getChanges(), [](const RenderObject& object) {
      return object.getTraceFeatures();
    });
  }

  bool Renderer3D::tracesAlphaCutouts() const
  {
    return m_tracedSummary.hasAny(s_traceAlphaCutout);
  }

  void Renderer3D::traceView(const RenderInfo* renderInfo,
                             const std::shared_ptr<PipelineManager>& pipelineManager,
                             const std::shared_ptr<LightingManager>& lightingManager,
                             const vk::DescriptorSet rayTracingOutputDescriptorSet,
                             const vk::DescriptorSet gbufferSet) const
  {
    if (renderInfo->rayPath == RayTracedPath::pipeline)
    {
      m_rayTracer->traceView(renderInfo, pipelineManager, lightingManager, rayTracingOutputDescriptorSet);
      return;
    }

    m_rayTracer->shadeView(renderInfo, pipelineManager, lightingManager, rayTracingOutputDescriptorSet, gbufferSet);
  }

  void Renderer3D::prepareTraceView(RenderInfo& renderInfo,
                                    PipelineManager& pipelineManager) const
  {
    if (renderInfo.rayPath != RayTracedPath::pipeline)
    {
      renderInfo.rayFeatures = reachableFeatures(renderInfo);

      pipelineManager.prepareRayQueryShading(renderInfo.rayFeatures,
                                             renderInfo.rayPath == RayTracedPath::rayQueryGBuffer);
    }
  }

  RayQueryFeatures Renderer3D::reachableFeatures(const RenderInfo& renderInfo) const
  {
    return reachableRayQueryFeatures(renderInfo.rayFeatures, m_viewClassesExact,
                                     m_tracedSummary.hasAny(s_traceRefractive), !m_volumeSurfacesToRender.empty(),
                                     m_tracedSummary.hasAny(s_traceTwoSided),
                                     renderInfo.lightsLeftOut || m_rayViewClasses.hasMaskedShadowRays());
  }

  RayTracedChoice Renderer3D::chooseViewRayTracedPath(const RayTracedPath requested,
                                                      const ViewMask viewMask,
                                                      const LightingManager& lightingManager) const
  {
    RayQueryScene scene {
      .cloud = m_cloudToRender != nullptr,
      .foliage = !m_swordfernsToRender.empty(),
      .volumeSurfaces = std::ranges::any_of(m_volumeSurfacesToRender, [viewMask](const VolumeSurfaceDraw& draw) {
        return draw.viewMask.includes(viewMask);
      }),
      .manyLights = !lightingManager.lightsFitCullEntries(),
      .forwardObjects = m_submitted.getForwardSceneViews().includes(viewMask)
    };

    m_tracedSummary.describe(scene, viewMask);

    // Volume surfaces too: the G-buffer's shading normal follows gl_FrontFacing, which mirroring turns around
    scene.mirroredObjects = scene.mirroredObjects || std::ranges::any_of(m_volumeSurfacesToRender,
      [viewMask](const VolumeSurfaceDraw& draw) {
        return draw.viewMask.includes(viewMask) && mirrorsFaces(draw.modelMatrix);
      });

    return chooseRayTracedPath(requested, scene);
  }

  void Renderer3D::renderRayTracingComposite(const RenderInfo* renderInfo,
                                             const std::shared_ptr<PipelineManager>& pipelineManager,
                                             const vk::DescriptorSet rayTracingImagesDescriptorSet,
                                             const size_t viewIndex) const
  {
    // The pass clears depth to the far plane and discards it at the end, so without a depth test after this nothing
    // reads the traced depth
    const PipelineType pipelineType = viewOnlyDrawsTestDepth(m_viewLists[viewIndex], *renderInfo)
      ? PipelineType::rayTracingComposite
      : PipelineType::rayTracingCompositeColor;

    pipelineManager->bindGraphicsPipeline(renderInfo->commandBuffer, pipelineType);

    pipelineManager->bindGraphicsPipelineDescriptorSet(
      renderInfo->commandBuffer,
      pipelineType,
      rayTracingImagesDescriptorSet,
      0
    );

    renderInfo->commandBuffer->draw(3, 1, 0, 0);
  }

  bool Renderer3D::showsGrid(const RenderInfo& view) const
  {
    return m_shouldRenderGrid && view.drawsGrid;
  }

  bool Renderer3D::viewOnlyDrawsTestDepth(const ViewDrawLists& lists,
                                          const RenderInfo& view) const
  {
    if (showsGrid(view) || !m_smokeSystemsToRender.empty() || particlesDrawIn(lists.viewMask))
    {
      return true;
    }

    for (const auto& [pipelineType, runs] : lists.pipelineRuns)
    {
      if (!runs.empty() && isViewOnlyPipeline(pipelineType))
      {
        return true;
      }
    }

    return testedLinesDrawIn(lists.viewMask);
  }

  bool Renderer3D::particlesDrawIn(const ViewMask view) const
  {
    return std::ranges::any_of(m_particleSystemsToRender, [view](const ParticleSystemSubmission& submission) {
      return submission.viewMask.includes(view);
    });
  }

  bool Renderer3D::testedLinesDrawIn(const ViewMask view) const
  {
    return m_lineViewMasks[static_cast<size_t>(DebugDepth::tested)].includes(view) ||
           m_lineViewMasks[static_cast<size_t>(DebugDepth::xray)].includes(view);
  }

  void Renderer3D::assignRayViewClasses(const std::span<const RenderInfo> views,
                                        LightingManager& lightingManager,
                                        const uint32_t currentFrame)
  {
    m_viewMaskScratch.clear();

    for (const RenderInfo& view : views)
    {
      m_viewMaskScratch.push_back(view.viewMask);
    }

    // What the TLAS holds that a view mask can hide: the scene entries and the volume surfaces
    m_submissionMaskScratch.clear();
    m_tracedSummary.appendViewMasks(m_submissionMaskScratch);

    for (const VolumeSurfaceDraw& draw : m_volumeSurfacesToRender)
    {
      m_submissionMaskScratch.push_back(draw.viewMask);
    }

    m_lightMaskScratch.clear();
    lightingManager.appendShadowViewMasks(m_lightMaskScratch);

    m_viewClassesExact = m_rayViewClasses.assign(m_viewMaskScratch, m_submissionMaskScratch, m_lightMaskScratch);
    lightingManager.setShadowCullMasks(currentFrame, m_rayViewClasses);
    m_rayTracer->setInstanceBits(m_rayViewClasses.getInstanceBits());

    if (!m_rayViewClasses.areLightClassesExact() && !m_warnedAboutLightClasses)
    {
      std::cerr << "A ray traced frame has no instance mask bit left for every set of light view masks; some lights are"
                << " also shadowed by objects they should not be" << std::endl;
      m_warnedAboutLightClasses = true;
    }

    if (!m_viewClassesExact && !m_warnedAboutViewClasses)
    {
      std::cerr << "More than " << s_viewClassCount
                << " views are told apart by their view masks in a ray traced frame; the extra views see each other's"
                << " submissions" << std::endl;
      m_warnedAboutViewClasses = true;
    }
  }

  void Renderer3D::clearViewLists()
  {
    for (ViewDrawLists& lists : m_viewLists)
    {
      for (auto& [_, runs] : lists.pipelineRuns)
      {
        runs.clear();
      }

      lists.volumeRuns.clear();
      lists.outlineRuns.clear();
      lists.outlineAlphaTestedRuns.clear();
      lists.volumeOutlineRuns.clear();
      lists.directionalCascades.clear();
      lists.directionalShadowCount = 0;
    }
  }

  void Renderer3D::createNewFrame()
  {
    clearViewLists();

    m_keptShadows.clear();
    m_pickRuns.clear();
    m_pickAlphaTestedRuns.clear();
    m_volumePickRuns.clear();

    m_submitted.clear();
    m_keptObjects.clear();
    m_keptRigs.clear();
    m_displacesRigs = false;

    m_outlineObjects.clear();
    m_outlineColors.clear();

    for (auto& batch : m_linesToRender)
    {
      batch.clear();
    }

    const auto now = std::chrono::steady_clock::now();
    std::erase_if(m_timedLines, [now](const TimedLine& timedLine) {
      return timedLine.expiry <= now;
    });

    m_swordfernsToRender.clear();

    advanceFoliageTime(now);

    // Counted whether or not a view rendered, so a gap in the frames is one the histories see
    ++m_sceneFrame;

    m_volumeSurfacesToRender.clear();
    m_volumeOutlines.clear();

    m_mousePicker->clearObjectsToMousePick(m_submitted.getBatchPickCount());

    // No list names an object the renderer does not own anymore. An application may call this after shutdown.
    if (m_assetManager)
    {
      m_assetManager->holdReleasedObjects(false);
    }

    m_smokeSystemsToRender.clear();
    for (const ParticleSystemSubmission& submission : m_particleSystemsToRender)
    {
      submission.system->endFrame();
    }

    m_particleSystemsToRender.clear();

    m_cloudToRender.reset();
  }

  void Renderer3D::advanceFoliageTime(const std::chrono::steady_clock::time_point now)
  {
    m_frameTime = std::chrono::duration<double>(now - m_foliageEpoch).count();

    const auto foliageTime = static_cast<float>(m_frameTime);

    // The first frame has no frame before it, so the velocity prepass sees no sway
    m_previousFoliageTime = m_hasFoliageTime ? m_foliageTime : foliageTime;
    m_foliageTime = foliageTime;
    m_hasFoliageTime = true;
  }

  void Renderer3D::enableGrid()
  {
    m_shouldRenderGrid = true;
  }

  void Renderer3D::disableGrid()
  {
    m_shouldRenderGrid = false;
  }

  bool Renderer3D::isGridEnabled() const
  {
    return m_shouldRenderGrid;
  }

  std::shared_ptr<MousePicker> Renderer3D::getMousePicker() const
  {
    return m_mousePicker;
  }

  void Renderer3D::renderObject(const std::shared_ptr<RenderObject>& renderObject,
                                const PipelineType pipelineType,
                                bool* mousePicked,
                                const ViewMask viewMask,
                                const PipelineParameters& parameters)
  {
    submit(renderObject, { .object = renderObject.get(), .pipelineType = pipelineType, .viewMask = viewMask,
                           .mousePicked = mousePicked, .parameters = &parameters },
           "Renderer3D::renderObject");
  }

  void Renderer3D::renderPickableObject(const std::shared_ptr<RenderObject>& renderObject,
                                        const PipelineType pipelineType,
                                        const ViewMask viewMask,
                                        const PipelineParameters& parameters)
  {
    submit(renderObject, { .object = renderObject.get(), .pipelineType = pipelineType, .viewMask = viewMask,
                           .pickable = true, .parameters = &parameters },
           "Renderer3D::renderPickableObject");
  }

  void Renderer3D::submit(const std::shared_ptr<RenderObject>& renderObject,
                          const ObjectSubmission& submission,
                          const char* function)
  {
    requireActive(function);
    requireArgument(renderObject, function, "renderObject");

    // Before anything is recorded of the submission
    validateSubmissions({ &submission, 1 }, function);

    m_keptObjects.push_back(renderObject);
    m_submitted.add({ &submission, 1 }, m_mousePicker->getPickList());
  }

  void Renderer3D::renderObjects(const std::span<const ObjectSubmission> submissions)
  {
    requireActive("Renderer3D::renderObjects");
    validateSubmissions(submissions, "Renderer3D::renderObjects");

    if (submissions.empty())
    {
      return;
    }

    // Until createNewFrame clears the list, so that memory running out between frames destroys none of them
    m_assetManager->holdReleasedObjects(true);

    m_submitted.add(submissions, m_mousePicker->getPickList());
  }

  void Renderer3D::renderRiggedObject(const std::shared_ptr<RiggedObject>& riggedObject,
                                      const PipelineType pipelineType,
                                      bool* mousePicked,
                                      const ViewMask viewMask)
  {
    requireActive("Renderer3D::renderRiggedObject");
    requireArgument(riggedObject, "Renderer3D::renderRiggedObject", "riggedObject");

    m_rigSubmissions.clear();

    for (const std::shared_ptr<RenderObject>& part : riggedObject->m_parts)
    {
      m_rigSubmissions.push_back({ .object = part.get(), .pipelineType = pipelineType, .viewMask = viewMask,
                                   .mousePicked = mousePicked });
    }

    // Before anything is recorded of the submission
    validateSubmissions(m_rigSubmissions, "Renderer3D::renderRiggedObject");

    if (!cullsByBounds(pipelineType))
    {
      // What is displaced or built from the vertices can differ from the skin by more than a level does
      riggedObject->m_skinLod.requireWhole(m_sceneFrame);
    }

    m_keptRigs.push_back(riggedObject);
    m_displacesRigs = m_displacesRigs || !cullsByBounds(pipelineType);
    m_submitted.add(m_rigSubmissions, m_mousePicker->getPickList());
  }

  void Renderer3D::renderBatch(const std::shared_ptr<ObjectBatch>& batch)
  {
    requireActive("Renderer3D::renderBatch");
    requireArgument(batch, "Renderer3D::renderBatch", "batch");

    m_submitted.addBatch(batch);
  }

  void Renderer3D::finishSubmissions()
  {
    const uint32_t pickShift = m_submitted.finish(m_mousePicker->m_picks, m_mousePicker->isPicking());

    if (pickShift == 0)
    {
      return;
    }

    // Volume surfaces took ids behind the batches' as they were
    m_mousePicker->shiftCandidateIds(pickShift);

    for (VolumeSurfaceDraw& draw : m_volumeSurfacesToRender)
    {
      draw.pickId += draw.pickId == 0 ? 0 : pickShift;
    }
  }

  std::optional<PickResult> Renderer3D::getPickResult() const
  {
    return m_mousePicker->getPickResult();
  }

  void Renderer3D::renderOutline(const std::shared_ptr<RenderObject>& renderObject,
                                 const glm::vec4 color,
                                 const ViewMask viewMask)
  {
    requireActive("Renderer3D::renderOutline");
    requireArgument(renderObject, "Renderer3D::renderOutline", "renderObject");

    m_outlineObjects.push_back({ renderObject, getOutlineMaskValue(color), viewMask });
  }

  void Renderer3D::renderRiggedOutline(const std::shared_ptr<RiggedObject>& riggedObject,
                                       const glm::vec4 color,
                                       const ViewMask viewMask)
  {
    requireActive("Renderer3D::renderRiggedOutline");
    requireArgument(riggedObject, "Renderer3D::renderRiggedOutline", "riggedObject");

    // One value for all, so that the outline runs around the whole
    const uint32_t maskValue = getOutlineMaskValue(color);

    for (const std::shared_ptr<RenderObject>& part : riggedObject->m_parts)
    {
      m_outlineObjects.push_back({ part, maskValue, viewMask });
    }

    // Skinned, also when nothing else draws it
    m_keptRigs.push_back(riggedObject);
  }

  void Renderer3D::renderOutline(const std::shared_ptr<VolumeSurface>& surface,
                                 const glm::mat4& modelMatrix,
                                 const glm::vec4 color,
                                 const ViewMask viewMask)
  {
    requireActive("Renderer3D::renderOutline");
    requireArgument(surface, "Renderer3D::renderOutline", "surface");

    m_volumeOutlines.push_back({ surface, modelMatrix, 0, getOutlineMaskValue(color), viewMask });
  }

  uint32_t Renderer3D::getOutlineMaskValue(const glm::vec4 color)
  {
    auto colorIt = std::ranges::find(m_outlineColors, color);

    if (colorIt == m_outlineColors.end())
    {
      if (m_outlineColors.size() >= s_maxOutlineColors)
      {
        // A selection effect shouldn't take the application down, so extra colors share the last one.
        if (!m_warnedAboutOutlineColors)
        {
          std::cerr << "More than " << s_maxOutlineColors << " outline colors in a frame; extra colors use the last one" << std::endl;
          m_warnedAboutOutlineColors = true;
        }

        colorIt = std::prev(m_outlineColors.end());
      }
      else
      {
        colorIt = m_outlineColors.insert(m_outlineColors.end(), color);
      }
    }

    return static_cast<uint32_t>(colorIt - m_outlineColors.begin()) + 1;
  }

  void Renderer3D::setOutlineWidth(const float pixels)
  {
    if (std::isnan(pixels))
    {
      return;
    }

    m_outlineWidth = std::clamp(pixels, 1.0f, 8.0f);
  }

  void Renderer3D::renderLine(const glm::vec3 start,
                              const glm::vec3 end,
                              const glm::vec4 color,
                              const float width,
                              const float lifetimeSeconds,
                              const DebugDepth depth,
                              const ViewMask viewMask)
  {
    const LineInstance line { start, end, color, width, viewMask.getBits() };

    // An enumerator outside the three draws like the default
    const auto mode = static_cast<size_t>(depth) < s_debugDepthModeCount ? depth : DebugDepth::tested;

    if (!(lifetimeSeconds > 0.0f))
    {
      m_linesToRender[static_cast<size_t>(mode)].push_back(line);
      return;
    }

    // Kept lines beyond what can be drawn are dropped oldest first, so the list can't grow without bound.
    if (m_timedLines.size() >= LinePipeline::s_maxLines)
    {
      m_timedLines.pop_front();
    }

    // Clamped so an enormous or infinite lifetime can't overflow the clock's integer duration.
    constexpr float maxLifetimeSeconds = 1.0e6f;

    m_timedLines.push_back({
      line,
      mode,
      std::chrono::steady_clock::now() + std::chrono::duration_cast<std::chrono::steady_clock::duration>(
        std::chrono::duration<float>(std::min(lifetimeSeconds, maxLifetimeSeconds)))
    });
  }

  void Renderer3D::renderBox(const glm::mat4& transform, const glm::vec3 halfExtents, const DebugStyle& style)
  {
    debugShapes::appendBox(m_shapeSegments, transform, halfExtents);
    renderShapeSegments(style);
  }

  void Renderer3D::renderBox(const glm::vec3 min, const glm::vec3 max, const DebugStyle& style)
  {
    renderBox(glm::translate(glm::mat4(1.0f), (min + max) * 0.5f), (max - min) * 0.5f, style);
  }

  void Renderer3D::renderSphere(const glm::vec3 center, const float radius, const DebugStyle& style)
  {
    debugShapes::appendSphere(m_shapeSegments, center, radius);
    renderShapeSegments(style);
  }

  void Renderer3D::renderCapsule(const glm::vec3 a, const glm::vec3 b, const float radius, const DebugStyle& style)
  {
    debugShapes::appendCapsule(m_shapeSegments, a, b, radius);
    renderShapeSegments(style);
  }

  void Renderer3D::renderCylinder(const glm::vec3 a, const glm::vec3 b, const float radius, const DebugStyle& style)
  {
    debugShapes::appendCylinder(m_shapeSegments, a, b, radius);
    renderShapeSegments(style);
  }

  void Renderer3D::renderCone(const glm::vec3 apex, const glm::vec3 baseCenter, const float radius, const DebugStyle& style)
  {
    debugShapes::appendCone(m_shapeSegments, apex, baseCenter, radius);
    renderShapeSegments(style);
  }

  void Renderer3D::renderArrow(const glm::vec3 from, const glm::vec3 to, const DebugStyle& style)
  {
    debugShapes::appendArrow(m_shapeSegments, from, to);
    renderShapeSegments(style);
  }

  void Renderer3D::renderFrustum(const glm::mat4& viewProjection, const DebugStyle& style)
  {
    debugShapes::appendFrustum(m_shapeSegments, viewProjection);
    renderShapeSegments(style);
  }

  void Renderer3D::renderAxes(const glm::mat4& transform,
                              const float length,
                              const float width,
                              const float lifetimeSeconds,
                              const DebugDepth depth,
                              const ViewMask viewMask)
  {
    bool finite = std::isfinite(length);
    for (int column = 0; column < 4; ++column)
    {
      for (int row = 0; row < 4; ++row)
      {
        finite = finite && std::isfinite(transform[column][row]);
      }
    }

    if (!finite)
    {
      return;
    }

    const auto origin = glm::vec3(transform * glm::vec4(0.0f, 0.0f, 0.0f, 1.0f));

    const std::array<glm::vec3, 3> directions {{ { 1, 0, 0 }, { 0, 1, 0 }, { 0, 0, 1 } }};
    for (const auto& direction : directions)
    {
      const auto end = glm::vec3(transform * glm::vec4(direction * length, 1.0f));
      renderLine(origin, end, { direction, 1.0f }, width, lifetimeSeconds, depth, viewMask);
    }
  }

  void Renderer3D::renderShapeSegments(const DebugStyle& style)
  {
    for (const auto& [start, end] : m_shapeSegments)
    {
      renderLine(start, end, style.color, style.width, style.lifetimeSeconds, style.depth, style.viewMask);
    }

    m_shapeSegments.clear();
  }

  void Renderer3D::clearLines()
  {
    m_timedLines.clear();
  }

  void Renderer3D::forgetView(const ViewMask view)
  {
    const uint32_t every = ViewMask::all().getBits();

    for (TimedLine& timedLine : m_timedLines)
    {
      if (timedLine.line.viewMask != every)
      {
        timedLine.line.viewMask &= ~view.getBits();
      }
    }

    std::erase_if(m_timedLines, [](const TimedLine& timedLine) {
      return timedLine.line.viewMask == 0;
    });
  }

  void Renderer3D::renderVolumeSurface(const std::shared_ptr<VolumeSurface>& surface,
                                       const glm::mat4& modelMatrix,
                                       bool* mousePicked,
                                       const ViewMask viewMask)
  {
    requireActive("Renderer3D::renderVolumeSurface");
    requireArgument(surface, "Renderer3D::renderVolumeSurface", "surface");

    const uint32_t pickId = mousePicked ? m_mousePicker->renderVolumeSurface(surface, mousePicked) : 0;

    surface->noteSubmission(modelMatrix, viewMask);

    m_volumeSurfacesToRender.push_back({ surface, modelMatrix, pickId, 0, viewMask });
  }

  VolumeChunkCounts Renderer3D::getVolumeChunkCounts() const
  {
    return m_volumeChunkCounts;
  }

  void Renderer3D::renderSwordfern(const Swordfern& swordfern)
  {
    requireActive("Renderer3D::renderSwordfern");

    m_swordfernsToRender.push_back(swordfern);
  }

  void Renderer3D::renderSmokeSystem(const std::shared_ptr<SmokeSystem>& smokeSystem)
  {
    requireActive("Renderer3D::renderSmokeSystem");
    requireArgument(smokeSystem, "Renderer3D::renderSmokeSystem", "smokeSystem");

    m_smokeSystemsToRender.push_back(smokeSystem);
  }

  const std::vector<std::shared_ptr<SmokeSystem>>& Renderer3D::getSmokeSystems() const
  {
    return m_smokeSystemsToRender;
  }

  void Renderer3D::renderParticleSystem(const std::shared_ptr<ParticleSystem>& system,
                                        const glm::mat4& modelMatrix,
                                        const ViewMask viewMask)
  {
    requireActive("Renderer3D::renderParticleSystem");
    requireArgument(system, "Renderer3D::renderParticleSystem", "system");

    // The list only grows within a frame, so a system submitted in it is still where its hint says
    const size_t hint = system->getSubmissionHint();

    if (hint < m_particleSystemsToRender.size() && m_particleSystemsToRender[hint].system == system)
    {
      m_particleSystemsToRender[hint].modelMatrix = modelMatrix;
      m_particleSystemsToRender[hint].viewMask = viewMask;

      return;
    }

    system->setSubmissionHint(static_cast<uint32_t>(m_particleSystemsToRender.size()));
    m_particleSystemsToRender.push_back(ParticleSystemSubmission { system, modelMatrix, viewMask });
  }

  const std::vector<ParticleSystemSubmission>& Renderer3D::getParticleSystems() const
  {
    return m_particleSystemsToRender;
  }

  vk::DescriptorSetLayout Renderer3D::getSceneDescriptorSetLayout() const
  {
    return m_sceneDescriptorSet->getDescriptorSetLayout();
  }

  vk::DescriptorSetLayout Renderer3D::getVelocityDescriptorSetLayout() const
  {
    return m_velocityDescriptorSet->getDescriptorSetLayout();
  }

  vk::DescriptorSetLayout Renderer3D::getNoiseDescriptorSetLayout() const
  {
    return m_noiseDescriptorSet->getDescriptorSetLayout();
  }

  vk::DescriptorSetLayout Renderer3D::getCubeMapDescriptorSetLayout() const
  {
    return m_cubeMapDescriptorSet->getDescriptorSetLayout();
  }

  vk::DescriptorSetLayout Renderer3D::getOutlineColorsDescriptorSetLayout() const
  {
    return m_outlineColorsDescriptorSet->getDescriptorSetLayout();
  }

  void Renderer3D::setCloudToRender(std::shared_ptr<Cloud> cloud)
  {
    requireActive("Renderer3D::setCloudToRender");

    m_cloudToRender = std::move(cloud);
  }

  void Renderer3D::createCommandPool()
  {
    const vk::CommandPoolCreateInfo poolInfo {
      .queueFamilyIndex = m_logicalDevice->getPhysicalDevice()->getQueueFamilies().graphicsFamily.value()
    };

    m_commandPool = m_logicalDevice->createCommandPool(poolInfo);
  }

  void Renderer3D::createDescriptorPool()
  {
    // The ray tracing texture array and volume palette arrays are the largest combined image sampler users
    const uint32_t textureSlots = m_logicalDevice->getPhysicalDevice()->getRayTracingTextureCapacity();

    std::vector<vk::DescriptorPoolSize> poolSizes {{
      {vk::DescriptorType::eCombinedImageSampler, m_logicalDevice->getMaxFramesInFlight() * (textureSlots + 2 * s_maxTracedVolumePalettes)},
      {vk::DescriptorType::eStorageImage, m_logicalDevice->getMaxFramesInFlight() * 4},
      {vk::DescriptorType::eStorageBuffer, m_logicalDevice->getMaxFramesInFlight() * 16},
    }};

    poolSizes.push_back({vk::DescriptorType::eUniformBuffer, m_logicalDevice->getMaxFramesInFlight() * 10});

    if (m_logicalDevice->getPhysicalDevice()->supportsRayTracing())
    {
      poolSizes.push_back({vk::DescriptorType::eAccelerationStructureKHR, m_logicalDevice->getMaxFramesInFlight() * 4});
    }

    const vk::DescriptorPoolCreateInfo poolCreateInfo {
      .maxSets = m_logicalDevice->getMaxFramesInFlight() * 31,
      .poolSizeCount = static_cast<uint32_t>(poolSizes.size()),
      .pPoolSizes = poolSizes.data()
    };

    m_descriptorPool = m_logicalDevice->createDescriptorPool(poolCreateInfo);
  }

  void Renderer3D::renderRenderObjectsByPipeline(const RenderInfo* renderInfo,
                                                 const std::shared_ptr<PipelineManager>& pipelineManager,
                                                 const std::shared_ptr<LightingManager>& lightingManager,
                                                 const ViewDrawLists& lists) const
  {
    for (const auto& [pipelineType, runs] : lists.pipelineRuns)
    {
      // In a deferred view the lighting pass has drawn what the G-buffer holds
      if (runs.empty() || (renderInfo->deferred && gbufferPipelineFor(pipelineType)))
      {
        continue;
      }

      renderRenderObjects(pipelineManager, lightingManager, renderInfo, pipelineType, runs);
    }
  }

  void Renderer3D::renderSmokeSystems(const RenderInfo* renderInfo,
                                      const std::shared_ptr<PipelineManager>& pipelineManager) const
  {
    pipelineManager->renderSmokePipeline(renderInfo, &m_smokeSystemsToRender);
  }

  void Renderer3D::renderParticleSystems(const RenderInfo* renderInfo,
                                         const std::shared_ptr<PipelineManager>& pipelineManager) const
  {
    if (!m_particleSystemsToRender.empty())
    {
      pipelineManager->renderParticlePipeline(renderInfo, &m_particleSystemsToRender);
    }
  }

  void Renderer3D::renderVolumeSurfaces(const RenderInfo* renderInfo,
                                        const std::shared_ptr<PipelineManager>& pipelineManager,
                                        const std::shared_ptr<LightingManager>& lightingManager,
                                        const ViewDrawLists& lists) const
  {
    if (lists.volumeRuns.empty())
    {
      return;
    }

    constexpr auto pipelineType = PipelineType::volumeSurface;
    const auto& commandBuffer = renderInfo->commandBuffer;

    pipelineManager->bindGraphicsPipeline(commandBuffer, pipelineType);

    // The scene set at 0 and the lighting set at 2; set 1 is the surface's palette, bound when a run's differs from the
    // last one's (a surface's chunks come in a row only by luck, so this is at most one bind per run)
    pipelineManager->bindGraphicsPipelineDescriptorSet(
      commandBuffer,
      pipelineType,
      m_sceneDescriptorSet->getDescriptorSet(renderInfo->currentFrame),
      0
    );

    pipelineManager->bindGraphicsPipelineDescriptorSet(
      commandBuffer,
      pipelineType,
      lightingManager->getLightingDescriptorSet()->getDescriptorSet(renderInfo->currentFrame),
      2
    );

    const VolumePalette* boundPalette = nullptr;

    for (const DrawRun& run : lists.volumeRuns)
    {
      if (run.palette != boundPalette)
      {
        boundPalette = run.palette;

        pipelineManager->bindGraphicsPipelineDescriptorSet(
          commandBuffer,
          pipelineType,
          boundPalette->getDescriptorSet(renderInfo->currentFrame),
          1
        );
      }

      run.mesh->draw(commandBuffer, run.firstInstance, run.instanceCount);
    }
  }

  void Renderer3D::renderGrid(const std::shared_ptr<PipelineManager>& pipelineManager,
                              const RenderInfo* renderInfo)
  {
    const PipelineType type = renderInfo->fogSet ? PipelineType::gridFog : PipelineType::grid;

    pipelineManager->bindGraphicsPipeline(renderInfo->commandBuffer, type);

    if (renderInfo->fogSet)
    {
      pipelineManager->bindGraphicsPipelineDescriptorSet(renderInfo->commandBuffer, type, renderInfo->fogSet, 0);
    }

    const GridPushConstant gridPC {
      .viewProj = renderInfo->getJitteredProjectionMatrix() * renderInfo->viewMatrix,
      .viewPosition = renderInfo->viewPosition
    };

    pipelineManager->pushGraphicsPipelineConstants<GridPushConstant>(
      renderInfo->commandBuffer,
      type,
      vk::ShaderStageFlagBits::eVertex | vk::ShaderStageFlagBits::eFragment,
      0,
      gridPC
    );

    renderInfo->commandBuffer->draw(4, 1, 0, 0);
  }

  void Renderer3D::renderRenderObjects(const std::shared_ptr<PipelineManager>& pipelineManager,
                                       const std::shared_ptr<LightingManager>& lightingManager,
                                       const RenderInfo* renderInfo,
                                       const PipelineType pipelineType,
                                       const std::vector<DrawRun>& runs) const
  {
    PipelineVariant bound = variantOf(runs.front());

    pipelineManager->bindGraphicsPipeline(renderInfo->commandBuffer, pipelineType, bound);

    bindDescriptorSets(pipelineManager, lightingManager, renderInfo->commandBuffer, pipelineType, renderInfo->currentFrame);

    // The runs are sorted by material, so a material's set is bound once however many models use it
    const Material* boundMaterial = nullptr;
    std::optional<uint32_t> pushedParameters;

    for (const DrawRun& run : runs)
    {
      pipelineManager->bindVariant(renderInfo->commandBuffer, pipelineType, variantOf(run), bound);

      if (run.parameters != pushedParameters)
      {
        pushedParameters = run.parameters;
        pushParameters(pipelineManager, renderInfo, pipelineType, pipelineType, run.parameters);
      }

      if (run.material != boundMaterial)
      {
        boundMaterial = run.material;

        pipelineManager->bindGraphicsPipelineDescriptorSet(
          renderInfo->commandBuffer,
          pipelineType,
          boundMaterial->getDescriptorSet(renderInfo->currentFrame),
          1
        );
      }

      run.model->draw(renderInfo->commandBuffer, run.firstInstance, run.instanceCount, run.level);
    }
  }

  void Renderer3D::pushParameters(const std::shared_ptr<PipelineManager>& pipelineManager,
                                  const RenderInfo* renderInfo,
                                  const PipelineType pipelineType,
                                  const PipelineType layoutType,
                                  const uint32_t parameters) const
  {
    const vk::ShaderStageFlags stages = pushConstantStages(pipelineType);

    std::visit([&]<typename T>(const T& values) {
      if constexpr (!std::is_same_v<T, std::monostate>)
      {
        const auto block = makePushConstant(values, renderInfo->viewPosition);

        pipelineManager->pushGraphicsPipelineConstants<std::remove_cv_t<decltype(block)>>(
          renderInfo->commandBuffer, layoutType, stages, 0, block);
      }
    }, m_submitted.getParameters()[parameters]);
  }

  void Renderer3D::bindDescriptorSets(const std::shared_ptr<PipelineManager>& pipelineManager,
                                      const std::shared_ptr<LightingManager>& lightingManager,
                                      const std::shared_ptr<CommandBuffer>& commandBuffer,
                                      const PipelineType pipelineType,
                                      const uint32_t currentFrame) const
  {
    // Set 0 is the scene, set 1 the material (bound per object). Rebound after every pipeline bind, since pipeline
    // layouts differ in their push constant ranges, which makes earlier sets incompatible.
    pipelineManager->bindGraphicsPipelineDescriptorSet(
      commandBuffer,
      pipelineType,
      m_sceneDescriptorSet->getDescriptorSet(currentFrame),
      0
    );

    if (pipelineType == PipelineType::cubeMap)
    {
      pipelineManager->bindGraphicsPipelineDescriptorSet(
        commandBuffer,
        pipelineType,
        m_cubeMapDescriptorSet->getDescriptorSet(currentFrame),
        2
      );
    }

    if (pipelineType == PipelineType::bumpyCurtain ||
        pipelineType == PipelineType::noisyEllipticalDots)
    {
      pipelineManager->bindGraphicsPipelineDescriptorSet(
        commandBuffer,
        pipelineType,
        m_noiseDescriptorSet->getDescriptorSet(currentFrame),
        3
      );
    }

    if (usesLightingSet(pipelineType))
    {
      pipelineManager->bindGraphicsPipelineDescriptorSet(
        commandBuffer,
        pipelineType,
        lightingManager->getLightingDescriptorSet()->getDescriptorSet(currentFrame),
        2
      );
    }
  }

  void Renderer3D::createSceneDescriptorSet()
  {
    m_objectTable = std::make_shared<ObjectTable>(m_logicalDevice);

    m_cameraUniform = std::make_shared<UniformBuffer>(m_logicalDevice, sizeof(SceneCamera));

    m_skyUniform = std::make_shared<UniformBuffer>(m_logicalDevice, sizeof(SkyUniform));

    constexpr vk::DescriptorSetLayoutBinding objectTableLayout {
      .binding = 0,
      .descriptorType = vk::DescriptorType::eStorageBuffer,
      .descriptorCount = 1,
      .stageFlags = vk::ShaderStageFlagBits::eVertex |
                    vk::ShaderStageFlagBits::eGeometry |
                    vk::ShaderStageFlagBits::eFragment
    };

    constexpr vk::DescriptorSetLayoutBinding cameraLayout {
      .binding = 1,
      .descriptorType = vk::DescriptorType::eUniformBuffer,
      .descriptorCount = 1,
      .stageFlags = vk::ShaderStageFlagBits::eVertex |
                    vk::ShaderStageFlagBits::eGeometry |
                    vk::ShaderStageFlagBits::eFragment
    };

    constexpr vk::DescriptorSetLayoutBinding drawSlotsLayout {
      .binding = 2,
      .descriptorType = vk::DescriptorType::eStorageBuffer,
      .descriptorCount = 1,
      .stageFlags = vk::ShaderStageFlagBits::eVertex
    };

    // The sky pass (VKE_SKY_BINDING in shaders/Sky.frag)
    constexpr vk::DescriptorSetLayoutBinding skyLayout {
      .binding = 3,
      .descriptorType = vk::DescriptorType::eUniformBuffer,
      .descriptorCount = 1,
      .stageFlags = vk::ShaderStageFlagBits::eFragment
    };

    m_sceneDescriptorSet = std::make_shared<DescriptorSet>(
      m_logicalDevice, m_descriptorPool, std::vector{ objectTableLayout, cameraLayout, drawSlotsLayout, skyLayout });
    m_sceneDescriptorSet->updateDescriptorSets([this](const vk::DescriptorSet descriptorSet, const size_t frame)
    {
      return getSceneDescriptorWrites(descriptorSet, frame);
    });

    createVelocityDescriptorSet();
  }

  void Renderer3D::createVelocityDescriptorSet()
  {
    m_velocityCameraUniform = std::make_shared<UniformBuffer>(m_logicalDevice, sizeof(VelocityCamera));

    constexpr vk::DescriptorSetLayoutBinding previousModelsLayout {
      .binding = 0,
      .descriptorType = vk::DescriptorType::eStorageBuffer,
      .descriptorCount = 1,
      .stageFlags = vk::ShaderStageFlagBits::eVertex
    };

    constexpr vk::DescriptorSetLayoutBinding velocityCameraLayout {
      .binding = 1,
      .descriptorType = vk::DescriptorType::eUniformBuffer,
      .descriptorCount = 1,
      .stageFlags = vk::ShaderStageFlagBits::eVertex
    };

    m_velocityDescriptorSet = std::make_shared<DescriptorSet>(
      m_logicalDevice, m_descriptorPool, std::vector{ previousModelsLayout, velocityCameraLayout });

    // The previous models (binding 0) are written when a frame first records velocity, as the buffer is made then
    m_velocityDescriptorSet->updateDescriptorSets([this](const vk::DescriptorSet descriptorSet, const size_t frame)
    {
      return std::array { m_velocityCameraUniform->getDescriptorSet(1, descriptorSet, frame) };
    });
  }

  std::array<vk::WriteDescriptorSet, 4> Renderer3D::getSceneDescriptorWrites(const vk::DescriptorSet descriptorSet,
                                                                             const size_t frame) const
  {
    const vk::WriteDescriptorSet objectTableWrite {
      .dstSet = descriptorSet,
      .dstBinding = 0,
      .descriptorCount = 1,
      .descriptorType = vk::DescriptorType::eStorageBuffer,
      .pBufferInfo = &m_objectTable->getBufferInfo(static_cast<uint32_t>(frame))
    };

    const vk::WriteDescriptorSet drawSlotsWrite {
      .dstSet = descriptorSet,
      .dstBinding = 2,
      .descriptorCount = 1,
      .descriptorType = vk::DescriptorType::eStorageBuffer,
      .pBufferInfo = &m_objectTable->getDrawSlotsBufferInfo(static_cast<uint32_t>(frame))
    };

    return {{
      objectTableWrite,
      m_cameraUniform->getDescriptorSet(1, descriptorSet, frame),
      drawSlotsWrite,
      m_skyUniform->getDescriptorSet(3, descriptorSet, frame)
    }};
  }

  void Renderer3D::createDescriptorSets()
  {
    m_noiseTexture = std::make_shared<Texture3D>(m_logicalDevice, m_commandPool, "assets/noise/noise3d.064.tex",
                                                 vk::SamplerAddressMode::eRepeat);

    std::array<std::string, 6> paths {
      "assets/cubeMap/nvposx.bmp",
      "assets/cubeMap/nvnegx.bmp",
      "assets/cubeMap/nvposy.bmp",
      "assets/cubeMap/nvnegy.bmp",
      "assets/cubeMap/nvposz.bmp",
      "assets/cubeMap/nvnegz.bmp"
    };
    m_cubeMapTexture = std::make_shared<TextureCubemap>(m_logicalDevice, m_commandPool, paths);

    constexpr vk::DescriptorSetLayoutBinding noiseSamplerLayout {
      .binding = 0,
      .descriptorType = vk::DescriptorType::eCombinedImageSampler,
      .descriptorCount = 1,
      .stageFlags = vk::ShaderStageFlagBits::eFragment
    };

    std::vector noiseLayoutBindings {
      noiseSamplerLayout
    };

    m_noiseDescriptorSet = std::make_shared<DescriptorSet>(m_logicalDevice, m_descriptorPool, noiseLayoutBindings);
    m_noiseDescriptorSet->updateDescriptorSets([this](const vk::DescriptorSet descriptorSet, [[maybe_unused]] const size_t frame)
    {
      std::vector descriptorWrites{{
        m_noiseTexture->getDescriptorSet(0, descriptorSet)
      }};

      return descriptorWrites;
    });

    constexpr vk::DescriptorSetLayoutBinding outlineColorsLayout {
      .binding = 0,
      .descriptorType = vk::DescriptorType::eUniformBuffer,
      .descriptorCount = 1,
      .stageFlags = vk::ShaderStageFlagBits::eFragment
    };

    m_outlineColorsUniform = std::make_shared<UniformBuffer>(m_logicalDevice, sizeof(glm::vec4) * (s_maxOutlineColors + 1));

    m_outlineColorsDescriptorSet = std::make_shared<DescriptorSet>(
      m_logicalDevice, m_descriptorPool, std::vector{ outlineColorsLayout });
    m_outlineColorsDescriptorSet->updateDescriptorSets([this](const vk::DescriptorSet descriptorSet, const size_t frame)
    {
      std::vector descriptorWrites{{
        m_outlineColorsUniform->getDescriptorSet(0, descriptorSet, frame)
      }};

      return descriptorWrites;
    });

    constexpr vk::DescriptorSetLayoutBinding cubeMapSamplerLayout {
      .binding = 1,
      .descriptorType = vk::DescriptorType::eCombinedImageSampler,
      .descriptorCount = 1,
      .stageFlags = vk::ShaderStageFlagBits::eFragment
    };

    std::vector cubeMapLayoutBindings {
      noiseSamplerLayout,
      cubeMapSamplerLayout
    };

    m_cubeMapDescriptorSet = std::make_shared<DescriptorSet>(m_logicalDevice, m_descriptorPool, cubeMapLayoutBindings);
    m_cubeMapDescriptorSet->updateDescriptorSets([this](const vk::DescriptorSet descriptorSet, [[maybe_unused]] const size_t frame)
    {
      std::vector descriptorWrites{{
        m_noiseTexture->getDescriptorSet(0, descriptorSet),
        m_cubeMapTexture->getDescriptorSet(1, descriptorSet)
      }};

      return descriptorWrites;
    });
  }

} // vke