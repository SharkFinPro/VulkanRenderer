#include "PipelineManager.h"
#include "PipelineConfig.h"
#include "PipelineConfig2D.h"
#include "PipelineConfigRenderObject.h"
#include "PipelineConfigGBuffer.h"
#include "PipelineConfigVelocity.h"
#include "components/pipelines/descriptorSets/DescriptorSet.h"
#include "components/assets/AssetManager.h"
#include "components/lighting/LightingManager.h"
#include "components/logicalDevice/LogicalDevice.h"
#include "components/physicalDevice/PhysicalDevice.h"
#include "components/lighting/LightTileBuffers.h"
#include "components/renderingManager/Exposure.h"
#include "components/renderingManager/RenderingManager.h"
#include <ranges>
#include <stdexcept>

namespace vke {

  PipelineManager::PipelineManager(std::shared_ptr<LogicalDevice> logicalDevice,
                                   const std::shared_ptr<RenderingManager>& renderingManager,
                                   const std::shared_ptr<LightingManager>& lightingManager,
                                   const std::shared_ptr<AssetManager>& assetManager)
    : m_logicalDevice(std::move(logicalDevice))
  {
    createCommandPool();

    createDescriptorPool();

    // No view exists yet, so only the pipelines follow the count
    renderingManager->updateSampleCount(nullptr);

    createPipelines(assetManager, renderingManager, lightingManager);
  }

  void PipelineManager::recreateScenePipelines()
  {
    for (auto& [pipelineType, options] : m_scenePipelineOptions)
    {
      options.states.multisampleState = gps::getMultsampleState(m_logicalDevice);

      createGraphicsPipeline(pipelineType, options);

      if (hasAlphaCutoutVariant(pipelineType))
      {
        createAlphaCutoutPipelines(pipelineType, options);
      }
    }

    m_linePipeline->recreateScenePipelines(m_logicalDevice);
    m_dotsPipeline->recreateScenePipelines(m_logicalDevice);
    m_smokePipeline->recreateScenePipelines(m_logicalDevice);
    m_particlePipeline->recreateScenePipelines(m_logicalDevice);
    m_swordfernPipeline->recreateScenePipelines(m_logicalDevice);
  }

  void PipelineManager::bindGraphicsPipeline(const std::shared_ptr<CommandBuffer>& commandBuffer,
                                             const PipelineType pipelineType,
                                             const PipelineVariant variant) const
  {
    getGraphicsPipeline(pipelineType, variant).bind(commandBuffer);
  }

  void PipelineManager::bindVariant(const std::shared_ptr<CommandBuffer>& commandBuffer,
                                    const PipelineType pipelineType,
                                    const PipelineVariant variant,
                                    PipelineVariant& bound) const
  {
    if (variant != bound)
    {
      bound = variant;
      bindGraphicsPipeline(commandBuffer, pipelineType, variant);
    }
  }

  void PipelineManager::bindGraphicsPipelineDescriptorSet(const std::shared_ptr<CommandBuffer>& commandBuffer,
                                                          const PipelineType pipelineType,
                                                          const vk::DescriptorSet descriptorSet,
                                                          const uint32_t location,
                                                          const PipelineVariant variant) const
  {
    const auto& graphicsPipeline = getGraphicsPipeline(pipelineType, variant);

    graphicsPipeline.bindDescriptorSet(commandBuffer, descriptorSet, location);
  }

  void PipelineManager::prepareViews(const uint32_t currentFrame) const
  {
    m_swordfernPipeline->refreshTextureDescriptor(currentFrame);
  }

  void PipelineManager::updateDotsPipeline(const uint32_t currentFrame) const
  {
    m_dotsPipeline->update(currentFrame);
  }

  void PipelineManager::renderDotsPipeline(const RenderInfo* renderInfo) const
  {
    m_dotsPipeline->render(renderInfo);
  }

  void PipelineManager::computeDotsPipeline(const std::shared_ptr<CommandBuffer>& commandBuffer,
                                            const uint32_t currentFrame) const
  {
    m_dotsPipeline->compute(commandBuffer, currentFrame);
  }

  void PipelineManager::renderSwordfernPipeline(const RenderInfo* renderInfo,
                                                const std::span<const Swordfern> ferns,
                                                const float time) const
  {
    m_swordfernPipeline->render(renderInfo, ferns, time);
  }

  void PipelineManager::renderSwordfernVelocity(const RenderInfo* renderInfo,
                                                const std::span<const Swordfern> ferns,
                                                vk::DescriptorSet velocityDescriptorSet,
                                                const float time,
                                                const float previousTime) const
  {
    m_swordfernPipeline->renderVelocity(renderInfo, ferns, velocityDescriptorSet, time, previousTime);
  }

  const SwordfernPipeline& PipelineManager::getSwordfernPipeline() const
  {
    return *m_swordfernPipeline;
  }

  const SkinningPipeline& PipelineManager::getSkinningPipeline() const
  {
    return *m_skinningPipeline;
  }

  void PipelineManager::renderSmokePipeline(const RenderInfo* renderInfo,
                                            const std::vector<std::shared_ptr<SmokeSystem>>* systems) const
  {
    m_smokePipeline->render(renderInfo, systems);
  }

  void PipelineManager::computeSmokePipeline(const std::shared_ptr<CommandBuffer>& commandBuffer,
                                             const uint32_t currentFrame,
                                             const std::vector<std::shared_ptr<SmokeSystem>>* systems) const
  {
    m_smokePipeline->compute(commandBuffer, currentFrame, systems);
  }

  void PipelineManager::renderParticlePipeline(const RenderInfo* renderInfo,
                                               const std::vector<ParticleSystemSubmission>* submissions) const
  {
    m_particlePipeline->render(renderInfo, submissions);
  }

  void PipelineManager::computeParticlePipeline(const std::shared_ptr<CommandBuffer>& commandBuffer,
                                                const uint32_t currentFrame,
                                                const std::vector<ParticleSystemSubmission>* submissions) const
  {
    m_particlePipeline->compute(commandBuffer, currentFrame, submissions);
  }

  void PipelineManager::uploadLines(const uint32_t currentFrame,
                                    const LineBatches& lines) const
  {
    m_linePipeline->upload(currentFrame, lines);
  }

  void PipelineManager::renderLinePipeline(const RenderInfo* renderInfo) const
  {
    m_linePipeline->render(renderInfo);
  }

  void PipelineManager::renderOnTopLinePipeline(const RenderInfo* renderInfo) const
  {
    m_linePipeline->renderOnTop(renderInfo);
  }

  void PipelineManager::recordExposure(const std::shared_ptr<CommandBuffer>& commandBuffer,
                                       const vk::DescriptorSet exposureDescriptorSet,
                                       const vk::Extent2D extent,
                                       const ExposureAveragePush& push,
                                       const bool buffersZeroed) const
  {
    m_exposurePipeline->record(commandBuffer, exposureDescriptorSet, extent, push, buffersZeroed);
  }

  void PipelineManager::recordFog(const FogRecordInfo& info) const
  {
    m_fogPipeline->record(info);
  }

  void PipelineManager::prepareTracedFog(const bool alphaCutouts) const
  {
    m_fogPipeline->prepareTraced(alphaCutouts);
  }

  void PipelineManager::recordLightTiles(const CommandBuffer& commandBuffer,
                                         const LightTileFrame& frame) const
  {
    m_lightTilePipeline->record(commandBuffer, frame);
  }

  void PipelineManager::recordParticleSort(const RenderInfo& renderInfo,
                                           const std::vector<ParticleSystemSubmission>& submissions) const
  {
    m_particlePipeline->recordSort(renderInfo, submissions);
  }

  void PipelineManager::recordViewUniforms(const RenderInfo& renderInfo) const
  {
    m_swordfernPipeline->recordViewUniforms(renderInfo);

    m_particlePipeline->recordViewUniforms(renderInfo);
  }

  void PipelineManager::doRayTracing(const std::shared_ptr<CommandBuffer>& commandBuffer,
                                     const vk::Extent2D extent) const
  {
    m_rayTracingPipeline->doRayTracing(commandBuffer, extent);
  }

  size_t PipelineManager::rayQueryShadingIndex(const RayQueryFeatures features,
                                               const bool readsGBuffer)
  {
    return features.bits() + (readsGBuffer ? 1u << rayQueryFeatureCount : 0u);
  }

  void PipelineManager::prepareRayQueryShading(const RayQueryFeatures features,
                                               const bool readsGBuffer)
  {
    auto& pipeline = m_rayQueryShadingPipelines[rayQueryShadingIndex(features, readsGBuffer)];

    if (!pipeline)
    {
      pipeline = std::make_unique<RayQueryShadingPipeline>(
        m_logicalDevice, m_rayQueryRayTracingLayout, m_rayQueryLightingLayout, m_rayQueryOutputLayout, features,
        readsGBuffer ? m_rayQueryGBufferLayout : vk::DescriptorSetLayout {});
    }
  }

  void PipelineManager::recordRayQueryShading(const CommandBuffer& commandBuffer,
                                              const RayQueryShadingSets& sets,
                                              const DeferredLightingPush* push,
                                              const RayQueryFeatures features,
                                              const vk::Extent2D extent) const
  {
    const auto& pipeline = m_rayQueryShadingPipelines[rayQueryShadingIndex(features, push != nullptr)];

    if (!pipeline)
    {
      throw std::logic_error("PipelineManager::recordRayQueryShading: the pipeline for the features was not prepared");
    }

    pipeline->record(commandBuffer, sets, push, extent);
  }

  void PipelineManager::bindRayTracingPipelineDescriptorSet(const std::shared_ptr<CommandBuffer>& commandBuffer,
                                                            const vk::DescriptorSet descriptorSet,
                                                            const uint32_t location) const
  {
    m_rayTracingPipeline->bindDescriptorSet(commandBuffer, descriptorSet, location);
  }

  void PipelineManager::createGraphicsPipeline(const PipelineType pipelineType,
                                               const GraphicsPipelineOptions& graphicsPipelineOptions)
  {
    auto replacement = std::make_unique<GraphicsPipeline>(m_logicalDevice, graphicsPipelineOptions);
    replacement->setDebugName(*m_logicalDevice, pipelineTypeName(pipelineType));

    auto& pipeline = m_graphicsPipelines[pipelineType];
    retirePipeline(pipeline);
    pipeline = std::move(replacement);

    if (hasTwoSidedVariant(pipelineType))
    {
      createVariantPipeline(pipelineType, { .twoSided = true }, graphicsPipelineOptions);
    }
  }

  void PipelineManager::createScenePipeline(const PipelineType pipelineType,
                                            const GraphicsPipelineOptions& graphicsPipelineOptions)
  {
    createGraphicsPipeline(pipelineType, graphicsPipelineOptions);

    m_scenePipelineOptions.insert_or_assign(pipelineType, graphicsPipelineOptions);
  }

  void PipelineManager::retirePipeline(std::unique_ptr<GraphicsPipeline>& pipeline) const
  {
    if (pipeline)
    {
      m_logicalDevice->retire(std::move(pipeline));
    }
  }

  void PipelineManager::createAlphaCutoutPipelines(const PipelineType pipelineType,
                                                   GraphicsPipelineOptions graphicsPipelineOptions)
  {
    graphicsPipelineOptions.alphaCutout = true;

    createVariantPipeline(pipelineType, { .alphaCutout = true }, graphicsPipelineOptions);

    if (hasTwoSidedVariant(pipelineType))
    {
      createVariantPipeline(pipelineType, { .twoSided = true, .alphaCutout = true }, graphicsPipelineOptions);
    }
  }

  size_t PipelineManager::variantIndex(const PipelineVariant variant)
  {
    // Past the base pipeline, which is in m_graphicsPipelines
    return (variant.twoSided ? 1u : 0u) + (variant.alphaCutout ? 2u : 0u) - 1u;
  }

  void PipelineManager::createVariantPipeline(const PipelineType pipelineType,
                                              const PipelineVariant variant,
                                              GraphicsPipelineOptions graphicsPipelineOptions)
  {
    if (variant.twoSided)
    {
      graphicsPipelineOptions.states.rasterizationState = gps::rasterizationStateNoCull;
      graphicsPipelineOptions.twoSided = true;
    }

    auto& pipeline = m_variantPipelines[pipelineType][variantIndex(variant)];
    auto replacement = std::make_unique<GraphicsPipeline>(m_logicalDevice, graphicsPipelineOptions);
    replacement->setDebugName(*m_logicalDevice, std::string(pipelineTypeName(pipelineType)) +
                                                (variant.alphaCutout ? " alpha cutout" : "") +
                                                (variant.twoSided ? " two-sided" : ""));

    retirePipeline(pipeline);
    pipeline = std::move(replacement);
  }

  void PipelineManager::createPipelines(const std::shared_ptr<AssetManager>& assetManager,
                                        const std::shared_ptr<RenderingManager>& renderingManager,
                                        const std::shared_ptr<LightingManager>& lightingManager)
  {
    create2DPipelines(assetManager);

    createRenderObjectPipelines(assetManager, renderingManager, lightingManager);

    createVelocityPipelines(assetManager, renderingManager);

    createGBufferPipelines(assetManager, renderingManager, lightingManager);

    createMiscPipelines(assetManager, renderingManager, lightingManager);

    createRayTracingPipeline(assetManager, renderingManager, lightingManager);
  }

  void PipelineManager::create2DPipelines(const std::shared_ptr<AssetManager>& assetManager)
  {
    createScenePipeline(PipelineType::rect, PipelineConfig::createRectPipelineOptions(m_logicalDevice));

    createScenePipeline(PipelineType::triangle, PipelineConfig::createTrianglePipelineOptions(m_logicalDevice));

    createScenePipeline(PipelineType::ellipse, PipelineConfig::createEllipsePipelineOptions(m_logicalDevice));

    createScenePipeline(PipelineType::font,
      PipelineConfig::createFontPipelineOptions(m_logicalDevice, assetManager->getFontDescriptorSetLayout()));
  }

  void PipelineManager::createRenderObjectPipelines(const std::shared_ptr<AssetManager>& assetManager,
                                                    const std::shared_ptr<RenderingManager>& renderingManager,
                                                    const std::shared_ptr<LightingManager>& lightingManager)
  {
    const auto sceneDescriptorSetLayout = renderingManager->getRenderer3D()->getSceneDescriptorSetLayout();
    const auto materialDescriptorSetLayout = assetManager->getMaterialDescriptorSetLayout();
    const auto lightingDescriptorSetLayout = lightingManager->getLightingDescriptorSet()->getDescriptorSetLayout();

    createScenePipeline(PipelineType::object,
      PipelineConfig::createObjectsPipelineOptions(m_logicalDevice, sceneDescriptorSetLayout, materialDescriptorSetLayout,
      lightingDescriptorSetLayout));

    createAlphaCutoutPipelines(PipelineType::object,
      PipelineConfig::createObjectsPipelineOptions(m_logicalDevice, sceneDescriptorSetLayout,
      materialDescriptorSetLayout, lightingDescriptorSetLayout));

    createScenePipeline(PipelineType::ellipticalDots,
      PipelineConfig::createEllipticalDotsPipelineOptions(m_logicalDevice, sceneDescriptorSetLayout, materialDescriptorSetLayout,
      lightingDescriptorSetLayout));

    createScenePipeline(PipelineType::noisyEllipticalDots,
      PipelineConfig::createNoisyEllipticalDotsPipelineOptions(m_logicalDevice, sceneDescriptorSetLayout, materialDescriptorSetLayout,
      lightingDescriptorSetLayout, renderingManager->getRenderer3D()->getNoiseDescriptorSetLayout()));

    createScenePipeline(PipelineType::bumpyCurtain,
      PipelineConfig::createBumpyCurtainPipelineOptions(m_logicalDevice, sceneDescriptorSetLayout, materialDescriptorSetLayout,
      lightingDescriptorSetLayout, renderingManager->getRenderer3D()->getNoiseDescriptorSetLayout()));

    createScenePipeline(PipelineType::curtain,
      PipelineConfig::createCurtainPipelineOptions(m_logicalDevice, sceneDescriptorSetLayout, materialDescriptorSetLayout,
      lightingDescriptorSetLayout));

    createScenePipeline(PipelineType::cubeMap,
      PipelineConfig::createCubeMapPipelineOptions(m_logicalDevice, sceneDescriptorSetLayout, materialDescriptorSetLayout,
      renderingManager->getRenderer3D()->getCubeMapDescriptorSetLayout()));

    createScenePipeline(PipelineType::texturedPlane,
      PipelineConfig::createTexturedPlanePipelineOptions(m_logicalDevice, sceneDescriptorSetLayout, materialDescriptorSetLayout));

    createScenePipeline(PipelineType::magnifyWhirlMosaic,
      PipelineConfig::createMagnifyWhirlMosaicPipelineOptions(m_logicalDevice, sceneDescriptorSetLayout, materialDescriptorSetLayout));

    createScenePipeline(PipelineType::snake,
      PipelineConfig::createSnakePipelineOptions(m_logicalDevice, sceneDescriptorSetLayout, materialDescriptorSetLayout,
      lightingDescriptorSetLayout));

    createScenePipeline(PipelineType::crosses,
      PipelineConfig::createCrossesPipelineOptions(m_logicalDevice, sceneDescriptorSetLayout, materialDescriptorSetLayout,
      lightingDescriptorSetLayout));

    createScenePipeline(PipelineType::volumeSurface,
      PipelineConfig::createVolumeSurfacePipelineOptions(m_logicalDevice, sceneDescriptorSetLayout,
      assetManager->getVolumeMaterialDescriptorSetLayout(),
      lightingDescriptorSetLayout));

    createGraphicsPipeline(PipelineType::volumeSurfaceShadow,
      PipelineConfig::createVolumeSurfaceShadowMapPipelineOptions(sceneDescriptorSetLayout));

    createGraphicsPipeline(PipelineType::volumeSurfacePointLightShadowMap,
      PipelineConfig::createVolumeSurfacePointLightShadowMapPipelineOptions(sceneDescriptorSetLayout));

    createGraphicsPipeline(PipelineType::volumeSurfaceMousePicking,
      PipelineConfig::createVolumeSurfaceMousePickingPipelineOptions(sceneDescriptorSetLayout));

    createGraphicsPipeline(PipelineType::volumeSurfaceOutlineMask,
      PipelineConfig::createVolumeSurfaceOutlineMaskPipelineOptions(sceneDescriptorSetLayout));

    createGraphicsPipeline(PipelineType::shadow,
      PipelineConfig::createShadowMapPipelineOptions(sceneDescriptorSetLayout));

    createGraphicsPipeline(PipelineType::pointLightShadowMap,
      PipelineConfig::createPointLightShadowMapPipelineOptions(sceneDescriptorSetLayout));

    createGraphicsPipeline(PipelineType::mousePicking,
      PipelineConfig::createMousePickingPipelineOptions(sceneDescriptorSetLayout));

    createAlphaCutoutPipelines(PipelineType::shadow,
      PipelineConfig::createShadowMapAlphaCutoutPipelineOptions(sceneDescriptorSetLayout, materialDescriptorSetLayout));

    createAlphaCutoutPipelines(PipelineType::pointLightShadowMap,
      PipelineConfig::createPointLightShadowMapAlphaCutoutPipelineOptions(sceneDescriptorSetLayout,
                                                                          materialDescriptorSetLayout));

    createGraphicsPipeline(PipelineType::mousePickingAlphaTested,
      PipelineConfig::createMousePickingAlphaTestedPipelineOptions(sceneDescriptorSetLayout, materialDescriptorSetLayout));

    createGraphicsPipeline(PipelineType::outlineMask,
      PipelineConfig::createOutlineMaskPipelineOptions(sceneDescriptorSetLayout));

    createGraphicsPipeline(PipelineType::outlineMaskAlphaTested,
      PipelineConfig::createOutlineMaskAlphaTestedPipelineOptions(sceneDescriptorSetLayout, materialDescriptorSetLayout));

    const auto outlineMaskDescriptorSetLayout = renderingManager->getOutlineMaskDescriptorSetLayout();
    const auto outlineColorsDescriptorSetLayout = renderingManager->getRenderer3D()->getOutlineColorsDescriptorSetLayout();

    createScenePipeline(PipelineType::outline,
      PipelineConfig::createOutlinePipelineOptions(m_logicalDevice,
      outlineMaskDescriptorSetLayout, outlineColorsDescriptorSetLayout));

    createScenePipeline(PipelineType::rayTracingComposite,
      PipelineConfig::createRayTracingCompositePipelineOptions(m_logicalDevice,
      renderingManager->getRayTracingImagesDescriptorSetLayout()));

    createScenePipeline(PipelineType::rayTracingCompositeColor,
      PipelineConfig::createRayTracingCompositeColorPipelineOptions(m_logicalDevice,
      renderingManager->getRayTracingImagesDescriptorSetLayout()));

    createScenePipeline(PipelineType::sky,
      PipelineConfig::createSkyPipelineOptions(m_logicalDevice, sceneDescriptorSetLayout));
  }

  void PipelineManager::createVelocityPipelines(const std::shared_ptr<AssetManager>& assetManager,
                                                const std::shared_ptr<RenderingManager>& renderingManager)
  {
    const auto renderer3D = renderingManager->getRenderer3D();
    const auto sceneLayout = renderer3D->getSceneDescriptorSetLayout();
    const auto materialLayout = assetManager->getMaterialDescriptorSetLayout();
    const auto velocityLayout = renderer3D->getVelocityDescriptorSetLayout();

    createGraphicsPipeline(PipelineType::velocityObject,
      PipelineConfig::createVelocityObjectPipelineOptions(sceneLayout, materialLayout, velocityLayout));

    createGraphicsPipeline(PipelineType::velocityObjectCullBack,
      PipelineConfig::createVelocityObjectCullBackPipelineOptions(sceneLayout, materialLayout, velocityLayout));

    createAlphaCutoutPipelines(PipelineType::velocityObjectCullBack,
      PipelineConfig::createVelocityObjectAlphaCutoutPipelineOptions(sceneLayout, materialLayout, velocityLayout));

    createGraphicsPipeline(PipelineType::velocityTexturedPlane,
      PipelineConfig::createVelocityTexturedPlanePipelineOptions(sceneLayout, materialLayout, velocityLayout));

    createGraphicsPipeline(PipelineType::velocityCurtain,
      PipelineConfig::createVelocityCurtainPipelineOptions(sceneLayout, materialLayout, velocityLayout));

    createGraphicsPipeline(PipelineType::velocityVolumeSurface,
      PipelineConfig::createVelocityVolumeSurfacePipelineOptions(sceneLayout, materialLayout, velocityLayout));

    createGraphicsPipeline(PipelineType::velocityDebug,
      PipelineConfig::createVelocityDebugPipelineOptions(renderingManager->getVelocityImagesDescriptorSetLayout()));

    createGraphicsPipeline(PipelineType::temporalResolve,
      PipelineConfig::createTemporalResolvePipelineOptions(renderingManager->getOffscreenImageDescriptorSetLayout(),
                                                           renderingManager->getVelocityImagesDescriptorSetLayout(),
                                                           renderingManager->getExposureDescriptorSetLayout()));
  }

  void PipelineManager::createGBufferPipelines(const std::shared_ptr<AssetManager>& assetManager,
                                               const std::shared_ptr<RenderingManager>& renderingManager,
                                               const std::shared_ptr<LightingManager>& lightingManager)
  {
    const auto renderer3D = renderingManager->getRenderer3D();
    const auto sceneLayout = renderer3D->getSceneDescriptorSetLayout();
    const auto velocityLayout = renderer3D->getVelocityDescriptorSetLayout();
    const LightingSpace space = m_logicalDevice->getLightingSpace();

    createGraphicsPipeline(PipelineType::gbufferObject,
      PipelineConfig::createGBufferObjectPipelineOptions(sceneLayout, assetManager->getMaterialDescriptorSetLayout(),
                                                         velocityLayout, space));

    createGraphicsPipeline(PipelineType::gbufferObjectTraced,
      PipelineConfig::createGBufferObjectTracedPipelineOptions(sceneLayout,
        assetManager->getMaterialDescriptorSetLayout(), velocityLayout, space));

    createAlphaCutoutPipelines(PipelineType::gbufferObject,
      PipelineConfig::createGBufferObjectPipelineOptions(sceneLayout, assetManager->getMaterialDescriptorSetLayout(),
                                                         velocityLayout, space));

    createAlphaCutoutPipelines(PipelineType::gbufferObjectTraced,
      PipelineConfig::createGBufferObjectTracedPipelineOptions(sceneLayout,
        assetManager->getMaterialDescriptorSetLayout(), velocityLayout, space));

    createGraphicsPipeline(PipelineType::gbufferVolumeSurface,
      PipelineConfig::createGBufferVolumeSurfacePipelineOptions(sceneLayout,
        assetManager->getVolumeMaterialDescriptorSetLayout(), velocityLayout, space));

    createGraphicsPipeline(PipelineType::gbufferDebug,
      PipelineConfig::createGBufferDebugPipelineOptions(renderingManager->getGBufferDescriptorSetLayout()));

    createScenePipeline(PipelineType::deferredLighting,
      PipelineConfig::createDeferredLightingPipelineOptions(m_logicalDevice,
        renderingManager->getGBufferDescriptorSetLayout(),
        lightingManager->getLightingDescriptorSet()->getDescriptorSetLayout()));
  }

  void PipelineManager::createMiscPipelines(const std::shared_ptr<AssetManager>& assetManager,
                                            const std::shared_ptr<RenderingManager>& renderingManager,
                                            const std::shared_ptr<LightingManager>& lightingManager)
  {
    m_dotsPipeline = std::make_unique<DotsPipeline>(m_logicalDevice, m_commandPool, m_descriptorPool);

    m_linePipeline = std::make_unique<LinePipeline>(m_logicalDevice, renderingManager->getFogDescriptorSetLayout());

    m_swordfernPipeline = std::make_unique<SwordfernPipeline>(
      m_logicalDevice, m_commandPool, m_descriptorPool, lightingManager->getLightingDescriptorSet(),
      renderingManager->getRenderer3D()->getVelocityDescriptorSetLayout());

    createScenePipeline(PipelineType::grid,
      PipelineConfig::createGridPipelineOptions(m_logicalDevice));

    createGraphicsPipeline(PipelineType::offscreenToSwapchain,
      PipelineConfig::createOffscreenToSwapchainPipelineOptions(
      renderingManager->getOffscreenImageDescriptorSetLayout(),
      renderingManager->getSwapChainImageFormat()));

    createGraphicsPipeline(PipelineType::tonemap,
      PipelineConfig::createTonemapPipelineOptions(renderingManager->getOffscreenImageDescriptorSetLayout(),
                                                   renderingManager->getExposureDescriptorSetLayout(),
                                                   renderingManager->getOffscreenImageDescriptorSetLayout()));

    createBloomPipelines(renderingManager);

    m_exposurePipeline = std::make_unique<ExposurePipeline>(
      m_logicalDevice, renderingManager->getExposureDescriptorSetLayout());

    createFogPipelines(assetManager, renderingManager, lightingManager);

    createLightTilePipelines(renderingManager, lightingManager);

    m_skinningPipeline = std::make_unique<SkinningPipeline>(m_logicalDevice);

    m_smokePipeline = std::make_unique<SmokePipeline>(
      m_logicalDevice, lightingManager->getLightingDescriptorSet(),
      assetManager->getSmokeSystemDescriptorSetLayout(), renderingManager->getFogDescriptorSetLayout());

    m_particlePipeline = std::make_unique<ParticlePipeline>(
      m_logicalDevice, *m_descriptorPool, assetManager->getParticleSystemDescriptorSetLayout(),
      renderingManager->getFogDescriptorSetLayout());
  }

  void PipelineManager::createBloomPipelines(const std::shared_ptr<RenderingManager>& renderingManager)
  {
    const vk::DescriptorSetLayout imageLayout = renderingManager->getOffscreenImageDescriptorSetLayout();
    const vk::DescriptorSetLayout exposureLayout = renderingManager->getExposureDescriptorSetLayout();
    const vk::Format bloomFormat = m_logicalDevice->getPhysicalDevice()->getBloomFormat();

    createGraphicsPipeline(PipelineType::tonemapBloom,
      PipelineConfig::createTonemapBloomPipelineOptions(imageLayout, exposureLayout, imageLayout, imageLayout));

    createGraphicsPipeline(PipelineType::bloomPrefilter,
      PipelineConfig::createBloomPrefilterPipelineOptions(imageLayout, exposureLayout, bloomFormat));

    createGraphicsPipeline(PipelineType::bloomDownsample,
      PipelineConfig::createBloomDownsamplePipelineOptions(imageLayout, bloomFormat));

    createGraphicsPipeline(PipelineType::bloomUpsample,
      PipelineConfig::createBloomUpsamplePipelineOptions(imageLayout, bloomFormat));
  }

  void PipelineManager::createLightTilePipelines(const std::shared_ptr<RenderingManager>& renderingManager,
                                                 const std::shared_ptr<LightingManager>& lightingManager)
  {
    const vk::DescriptorSetLayout tileLayout = lightingManager->getLightTileBuffers().getDescriptorSetLayout();

    m_lightTilePipeline = std::make_unique<LightTilePipeline>(m_logicalDevice, tileLayout);

    createGraphicsPipeline(PipelineType::lightTileDebug,
      PipelineConfig::createLightTileDebugPipelineOptions(renderingManager->getOffscreenImageDescriptorSetLayout(),
                                                          renderingManager->getVelocityImagesDescriptorSetLayout(),
                                                          tileLayout));
  }

  void PipelineManager::createFogPipelines(const std::shared_ptr<AssetManager>& assetManager,
                                           const std::shared_ptr<RenderingManager>& renderingManager,
                                           const std::shared_ptr<LightingManager>& lightingManager)
  {
    const vk::DescriptorSetLayout fogLayout = renderingManager->getFogDescriptorSetLayout();

    m_fogPipeline = std::make_unique<FogPipeline>(
      m_logicalDevice, fogLayout, lightingManager->getLightingDescriptorSet()->getDescriptorSetLayout(),
      assetManager->getRayTracingDescriptorSetLayout());

    createScenePipeline(PipelineType::fogApply,
      PipelineConfig::createFogApplyPipelineOptions(m_logicalDevice, fogLayout));

    createScenePipeline(PipelineType::gridFog,
      PipelineConfig::createGridPipelineOptions(m_logicalDevice, "assets/shaders/GridFogged.frag.spv", { fogLayout }));
  }

  void PipelineManager::createCommandPool()
  {
    const vk::CommandPoolCreateInfo poolInfo {
      .queueFamilyIndex = m_logicalDevice->getPhysicalDevice()->getQueueFamilies().graphicsFamily.value()
    };

    m_commandPool = m_logicalDevice->createCommandPool(poolInfo);
  }

  void PipelineManager::createDescriptorPool()
  {
    const std::array<vk::DescriptorPoolSize, 3> poolSizes {{
      { vk::DescriptorType::eUniformBuffer,        m_logicalDevice->getMaxFramesInFlight() * 30 },
      { vk::DescriptorType::eStorageBuffer,        m_logicalDevice->getMaxFramesInFlight() * 2  },
      { vk::DescriptorType::eCombinedImageSampler, m_logicalDevice->getMaxFramesInFlight() * 2  }
    }};

    const vk::DescriptorPoolCreateInfo poolCreateInfo {
      .maxSets = m_logicalDevice->getMaxFramesInFlight() * 30,
      .poolSizeCount = static_cast<uint32_t>(poolSizes.size()),
      .pPoolSizes = poolSizes.data()
    };

    m_descriptorPool = m_logicalDevice->createDescriptorPool(poolCreateInfo);
  }

  const GraphicsPipeline& PipelineManager::getGraphicsPipeline(const PipelineType pipelineType,
                                                               PipelineVariant variant) const
  {
    variant.twoSided = variant.twoSided && hasTwoSidedVariant(pipelineType);
    variant.alphaCutout = variant.alphaCutout && hasAlphaCutoutVariant(pipelineType);

    if (variant != PipelineVariant {})
    {
      return *m_variantPipelines.at(pipelineType)[variantIndex(variant)];
    }

    const auto it = m_graphicsPipelines.find(pipelineType);
    if (it == m_graphicsPipelines.end())
    {
      throw std::runtime_error("Pipeline for the given type does not exist");
    }

    return *it->second;
  }

  void PipelineManager::createRayTracingPipeline(const std::shared_ptr<AssetManager>& assetManager,
                                                 const std::shared_ptr<RenderingManager>& renderingManager,
                                                 const std::shared_ptr<LightingManager>& lightingManager)
  {
    if (!m_logicalDevice->getPhysicalDevice()->supportsRayTracing())
    {
      return;
    }

    RayTracingPipelineConfig rtConfig {
      .shaders {
        .rayGenerationShader = "assets/shaders/rayTracing/object.rgen.spv",
        .missShaders = {
          "assets/shaders/rayTracing/sky.rmiss.spv",
          "assets/shaders/rayTracing/shadow.rmiss.spv"
        },
        .hitGroups = {
          { .closestHitShader = "assets/shaders/rayTracing/object.rchit.spv",
            .anyHitShader = "assets/shaders/rayTracing/object.rahit.spv" },
          { .closestHitShader = "assets/shaders/rayTracing/cloud.rchit.spv", .intersectionShader = "assets/shaders/rayTracing/cloud.rint.spv" },
          { .closestHitShader = "assets/shaders/rayTracing/volume.rchit.spv" },
          { .closestHitShader = "assets/shaders/rayTracing/foliage.rchit.spv", .anyHitShader = "assets/shaders/rayTracing/foliage.rahit.spv" }
        },
      },
      .descriptorSetLayouts {
        assetManager->getRayTracingDescriptorSetLayout(),
        lightingManager->getLightingDescriptorSet()->getDescriptorSetLayout(),
        renderingManager->getRayTracingOutputDescriptorSetLayout()
      }
    };

    m_rayTracingPipeline = std::make_unique<RayTracingPipeline>(m_logicalDevice, rtConfig);

    m_rayQueryRayTracingLayout = assetManager->getRayTracingDescriptorSetLayout();
    m_rayQueryLightingLayout = lightingManager->getLightingDescriptorSet()->getDescriptorSetLayout();
    m_rayQueryOutputLayout = renderingManager->getRayTracingOutputDescriptorSetLayout();
    m_rayQueryGBufferLayout = renderingManager->getGBufferDescriptorSetLayout();
  }

} // namespace vke