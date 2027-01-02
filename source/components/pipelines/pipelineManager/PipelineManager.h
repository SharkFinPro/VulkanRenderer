#ifndef VKE_PIPELINEMANAGER_H
#define VKE_PIPELINEMANAGER_H

#include "components/pipelines/RayTracingPipeline.h"
#include "components/pipelines/implementations/DotsPipeline.h"
#include "components/pipelines/implementations/ExposurePipeline.h"
#include "components/pipelines/implementations/FogPipeline.h"
#include "components/pipelines/implementations/LightTilePipeline.h"
#include "components/pipelines/implementations/LinePipeline.h"
#include "components/pipelines/implementations/ParticlePipeline.h"
#include "components/pipelines/implementations/RayQueryShadingPipeline.h"
#include "components/pipelines/implementations/SkinningPipeline.h"
#include "components/pipelines/implementations/SmokePipeline.h"
#include "components/pipelines/implementations/foliage/SwordfernPipeline.h"
#include "components/pipelines/implementations/common/PipelineTypes.h"
#include "components/renderingManager/renderer3D/DrawRun.h"
#include <vulkan/vulkan_raii.hpp>
#include <array>
#include <memory>
#include <span>
#include <unordered_map>
#include <vector>

namespace vke {

  class AssetManager;
  class LightingManager;
  class RenderingManager;
  struct ExposureAveragePush;

  class PipelineManager {
  public:
    PipelineManager(std::shared_ptr<LogicalDevice> logicalDevice,
                    const std::shared_ptr<RenderingManager>& renderingManager,
                    const std::shared_ptr<LightingManager>& lightingManager,
                    const std::shared_ptr<AssetManager>& assetManager);

    // The variant asked for, or the closest the pipeline has (hasTwoSidedVariant, hasAlphaCutoutVariant). A two-sided
    // variant's layout is defined as the main pipeline's is, so bound descriptor sets and pushed constants carry over;
    // an alpha cutout shadow variant adds the material set, at 1, to its layout.
    void bindGraphicsPipeline(const std::shared_ptr<CommandBuffer>& commandBuffer,
                              PipelineType pipelineType,
                              PipelineVariant variant = {}) const;

    // For a loop over draw runs with the pipeline bound: binds another variant where a run's differs from bound, which
    // it updates
    void bindVariant(const std::shared_ptr<CommandBuffer>& commandBuffer,
                     PipelineType pipelineType,
                     PipelineVariant variant,
                     PipelineVariant& bound) const;

    template<typename T>
    void pushGraphicsPipelineConstants(const std::shared_ptr<CommandBuffer>& commandBuffer,
                                       PipelineType pipelineType,
                                       vk::ShaderStageFlags stageFlags,
                                       uint32_t offset,
                                       const T& data) const;

    void bindGraphicsPipelineDescriptorSet(const std::shared_ptr<CommandBuffer>& commandBuffer,
                                           PipelineType pipelineType,
                                           vk::DescriptorSet descriptorSet,
                                           uint32_t location,
                                           PipelineVariant variant = {}) const;

    // Makes every pipeline drawn in the views' scene passes again for LogicalDevice::getSceneSampleCount, retiring the
    // old ones. The rest are one sample always. Call before anything of the frame binds one.
    void recreateScenePipelines();

    // Once per frame, before any view is recorded: what recording the views would otherwise change, while several threads
    // may record them.
    void prepareViews(uint32_t currentFrame) const;

    // Once per frame, before any view is recorded.
    void updateDotsPipeline(uint32_t currentFrame) const;

    void renderDotsPipeline(const RenderInfo* renderInfo) const;

    void computeDotsPipeline(const std::shared_ptr<CommandBuffer>& commandBuffer,
                             uint32_t currentFrame) const;

    void renderSwordfernPipeline(const RenderInfo* renderInfo,
                                 std::span<const Swordfern> ferns,
                                 float time) const;

    // The velocity prepass's draw of the ferns (FoliagePipeline::velocityPipeline), with the frame's velocity set at 2
    void renderSwordfernVelocity(const RenderInfo* renderInfo,
                                 std::span<const Swordfern> ferns,
                                 vk::DescriptorSet velocityDescriptorSet,
                                 float time,
                                 float previousTime) const;

    [[nodiscard]] const SwordfernPipeline& getSwordfernPipeline() const;

    [[nodiscard]] const SkinningPipeline& getSkinningPipeline() const;

    void renderSmokePipeline(const RenderInfo* renderInfo,
                             const std::vector<std::shared_ptr<SmokeSystem>>* systems) const;

    void computeSmokePipeline(const std::shared_ptr<CommandBuffer>& commandBuffer,
                              uint32_t currentFrame,
                              const std::vector<std::shared_ptr<SmokeSystem>>* systems) const;

    void renderParticlePipeline(const RenderInfo* renderInfo,
                                const std::vector<ParticleSystemSubmission>* submissions) const;

    void computeParticlePipeline(const std::shared_ptr<CommandBuffer>& commandBuffer,
                                 uint32_t currentFrame,
                                 const std::vector<ParticleSystemSubmission>* submissions) const;

    // Sorts the alpha blended particle systems the view draws, for its camera; once per view, after recordViewUniforms
    // and its barriers, outside render passes.
    void recordParticleSort(const RenderInfo& renderInfo,
                            const std::vector<ParticleSystemSubmission>& submissions) const;

    // Measures the view's scene color for automatic exposure (ExposurePipeline::record); once per view, in the post
    // chain before the tonemap pass, outside render passes.
    void recordExposure(const std::shared_ptr<CommandBuffer>& commandBuffer,
                        vk::DescriptorSet exposureDescriptorSet,
                        vk::Extent2D extent,
                        const ExposureAveragePush& push,
                        bool buffersZeroed) const;

    // The compute passes of a view's volumetric fog (FogPipeline::record); once per view, between the two parts of its
    // scene pass
    void recordFog(const FogRecordInfo& info) const;

    // Before the views are recorded, when a traced one has fog (FogPipeline::prepareTraced)
    void prepareTracedFog(bool alphaCutouts) const;

    // The compute pass of the frame's light tiles (LightTilePipeline::record), before the views that read them
    void recordLightTiles(const CommandBuffer& commandBuffer,
                          const LightTileFrame& frame) const;

    // Uploads the frame's lines; once per frame, before any view is recorded.
    void uploadLines(uint32_t currentFrame,
                     const LineBatches& lines) const;

    // Draws the uploaded tested and x-ray lines; the on-top ones wait for renderOnTopLinePipeline.
    void renderLinePipeline(const RenderInfo* renderInfo) const;

    void renderOnTopLinePipeline(const RenderInfo* renderInfo) const;

    // Records every pipeline's uniform that depends on the view (the foliage kinds' view projection, the particles'
    // camera), once per view, between the barriers Renderer3D::recordViewUniforms issues.
    void recordViewUniforms(const RenderInfo& renderInfo) const;

    void doRayTracing(const std::shared_ptr<CommandBuffer>& commandBuffer,
                      vk::Extent2D extent) const;

    void bindRayTracingPipelineDescriptorSet(const std::shared_ptr<CommandBuffer>& commandBuffer,
                                             vk::DescriptorSet descriptorSet,
                                             uint32_t location) const;

    // Creates the pipeline recordRayQueryShading uses for the features if there is none yet; before the views are
    // recorded, which several threads may do. Only on a device that ray traces.
    void prepareRayQueryShading(RayQueryFeatures features,
                                bool readsGBuffer);

    // Shades a ray traced view with ray queries (RayQueryShadingPipeline::record); push is null for the variant that
    // finds its first surfaces itself. prepareRayQueryShading has made the pipeline.
    void recordRayQueryShading(const CommandBuffer& commandBuffer,
                               const RayQueryShadingSets& sets,
                               const DeferredLightingPush* push,
                               RayQueryFeatures features,
                               vk::Extent2D extent) const;

    template<typename T>
    void pushRayTracingPipelineConstants(const std::shared_ptr<CommandBuffer>& commandBuffer,
                                         vk::ShaderStageFlags stageFlags,
                                         uint32_t offset,
                                         const T& data) const;

  private:
    std::shared_ptr<LogicalDevice> m_logicalDevice;

    vk::raii::CommandPool m_commandPool = nullptr;

    vk::raii::DescriptorPool m_descriptorPool = nullptr;

    std::unique_ptr<DotsPipeline> m_dotsPipeline;

    std::unique_ptr<SkinningPipeline> m_skinningPipeline;

    std::unique_ptr<SmokePipeline> m_smokePipeline;

    std::unique_ptr<ParticlePipeline> m_particlePipeline;

    std::unique_ptr<LinePipeline> m_linePipeline;

    std::unique_ptr<ExposurePipeline> m_exposurePipeline;

    std::unique_ptr<FogPipeline> m_fogPipeline;

    std::unique_ptr<LightTilePipeline> m_lightTilePipeline;

    std::unique_ptr<SwordfernPipeline> m_swordfernPipeline;

    std::unordered_map<PipelineType, std::unique_ptr<GraphicsPipeline>> m_graphicsPipelines;

    // Two-sided, alpha cutout and both (variantIndex)
    std::unordered_map<PipelineType, std::array<std::unique_ptr<GraphicsPipeline>, 3>> m_variantPipelines;

    // What createScenePipeline made each pipeline of, for recreateScenePipelines
    std::unordered_map<PipelineType, GraphicsPipelineOptions> m_scenePipelineOptions;

    std::unique_ptr<RayTracingPipeline> m_rayTracingPipeline;

    // By feature bits, the variants that read a G-buffer after those that do not
    std::array<std::unique_ptr<RayQueryShadingPipeline>, 2u << rayQueryFeatureCount> m_rayQueryShadingPipelines;
    vk::DescriptorSetLayout m_rayQueryRayTracingLayout;
    vk::DescriptorSetLayout m_rayQueryLightingLayout;
    vk::DescriptorSetLayout m_rayQueryOutputLayout;
    vk::DescriptorSetLayout m_rayQueryGBufferLayout;

    // Where the pipeline for the features is in m_rayQueryShadingPipelines
    [[nodiscard]] static size_t rayQueryShadingIndex(RayQueryFeatures features,
                                                     bool readsGBuffer);

    void createGraphicsPipeline(PipelineType pipelineType,
                                const GraphicsPipelineOptions& graphicsPipelineOptions);

    // createGraphicsPipeline for one drawn in the views' scene passes, which has their sample count
    void createScenePipeline(PipelineType pipelineType,
                             const GraphicsPipelineOptions& graphicsPipelineOptions);

    void retirePipeline(std::unique_ptr<GraphicsPipeline>& pipeline) const;

    // The alpha cutout variants of a pipeline in alphaCutoutPipelineTypes, from the options of their one-sided one
    void createAlphaCutoutPipelines(PipelineType pipelineType,
                                    GraphicsPipelineOptions graphicsPipelineOptions);

    void createVariantPipeline(PipelineType pipelineType,
                               PipelineVariant variant,
                               GraphicsPipelineOptions graphicsPipelineOptions);

    [[nodiscard]] static size_t variantIndex(PipelineVariant variant);

    void createPipelines(const std::shared_ptr<AssetManager>& assetManager,
                         const std::shared_ptr<RenderingManager>& renderingManager,
                         const std::shared_ptr<LightingManager>& lightingManager);

    void create2DPipelines(const std::shared_ptr<AssetManager>& assetManager);

    void createVelocityPipelines(const std::shared_ptr<AssetManager>& assetManager,
                                 const std::shared_ptr<RenderingManager>& renderingManager);

    void createGBufferPipelines(const std::shared_ptr<AssetManager>& assetManager,
                                const std::shared_ptr<RenderingManager>& renderingManager,
                                const std::shared_ptr<LightingManager>& lightingManager);

    void createRenderObjectPipelines(const std::shared_ptr<AssetManager>& assetManager,
                                     const std::shared_ptr<RenderingManager>& renderingManager,
                                     const std::shared_ptr<LightingManager>& lightingManager);

    void createMiscPipelines(const std::shared_ptr<AssetManager>& assetManager,
                             const std::shared_ptr<RenderingManager>& renderingManager,
                             const std::shared_ptr<LightingManager>& lightingManager);

    // The bloom's pipelines and the tonemap that composites it; they draw only for views with bloom
    void createBloomPipelines(const std::shared_ptr<RenderingManager>& renderingManager);

    // The light tile pass and the debug view of its result
    void createLightTilePipelines(const std::shared_ptr<RenderingManager>& renderingManager,
                                  const std::shared_ptr<LightingManager>& lightingManager);

    void createFogPipelines(const std::shared_ptr<AssetManager>& assetManager,
                            const std::shared_ptr<RenderingManager>& renderingManager,
                            const std::shared_ptr<LightingManager>& lightingManager);

    void createCommandPool();

    void createDescriptorPool();

    [[nodiscard]] const GraphicsPipeline& getGraphicsPipeline(PipelineType pipelineType,
                                                              PipelineVariant variant = {}) const;

    void createRayTracingPipeline(const std::shared_ptr<AssetManager>& assetManager,
                                  const std::shared_ptr<RenderingManager>& renderingManager,
                                  const std::shared_ptr<LightingManager>& lightingManager);
  };

  template<typename T>
  void PipelineManager::pushGraphicsPipelineConstants(const std::shared_ptr<CommandBuffer>& commandBuffer,
                                                      const PipelineType pipelineType,
                                                      const vk::ShaderStageFlags stageFlags,
                                                      const uint32_t offset,
                                                      const T& data) const
  {
    const auto& graphicsPipeline = getGraphicsPipeline(pipelineType);

    graphicsPipeline.pushConstants<T>(commandBuffer, stageFlags, offset, data);
  }

  template<typename T>
  void PipelineManager::pushRayTracingPipelineConstants(const std::shared_ptr<CommandBuffer>& commandBuffer,
                                                        const vk::ShaderStageFlags stageFlags,
                                                        const uint32_t offset,
                                                        const T& data) const
  {
    m_rayTracingPipeline->pushConstants<T>(commandBuffer, stageFlags, offset, data);
  }
} // namespace vke

#endif //VKE_PIPELINEMANAGER_H