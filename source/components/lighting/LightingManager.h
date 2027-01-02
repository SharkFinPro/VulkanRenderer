#ifndef VKE_LIGHTINGMANAGER_H
#define VKE_LIGHTINGMANAGER_H

#include "components/logicalDevice/DeviceObject.h"
#include "components/pipelines/uniformBuffers/MappedStorageBuffer.h"
#include "components/renderingManager/renderer3D/DrawRun.h"
#include "components/renderingManager/ViewMask.h"
#include "LightingDetail.h"
#include "lights/Light.h"
#include "lights/DirectionalShadow.h"
#include "lights/LightHierarchy.h"
#include "lights/LightSelection.h"
#include "lights/LightTiles.h"
#include "lights/LightUniforms.h"
#include "lights/ShadowFade.h"
#include "lights/ShadowImpact.h"
#include "lights/ShadowMapLimits.h"
#include "lights/ShadowQuality.h"
#include "ShadowMapPool.h"
#include <glm/vec3.hpp>
#include <vulkan/vulkan_raii.hpp>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <vector>

namespace vke {

  class CommandBuffer;
  class DescriptorSet;
  class ImageResource;
  class Light;
  class PointLight;
  class SpotLight;
  class DirectionalLight;
  class LightTileBuffers;
  class LogicalDevice;
  class PipelineManager;
  class RayViewClasses;
  class UniformBuffer;

  // What the point and spot light shadow passes draw: runs of render objects and runs of volume surface chunks, six lists
  // per point light with a shadow map (one per cube face, in face order) and one per spot light with one (see
  // renderShadowMaps). The directional lights' are per view; see renderDirectionalShadowMaps.
  struct ShadowDrawLists {
    std::span<const std::vector<DrawRun>> pointLightFaceRuns;
    std::span<const std::vector<DrawRun>> spotLightRuns;
    std::span<const std::vector<DrawRun>> volumePointLightFaceRuns;
    std::span<const std::vector<DrawRun>> volumeSpotLightRuns;
  };

  // After shutdown() it is inert: creating a light or updating throws std::logic_error. Lights it created stay valid
  // objects (shut down with it) that no longer own any GPU resource. A null pointer argument to renderLight() throws
  // std::invalid_argument.
  class LightingManager final : public DeviceObject {
  public:
    // Throws std::invalid_argument for limits past what the device can bind (GpuCapabilities::maxShadowMaps) and as
    // setShadowQuality and setLightingDetail do
    explicit LightingManager(std::shared_ptr<LogicalDevice> logicalDevice,
                             const ShadowMapLimits& shadowMapLimits = {},
                             const ShadowQuality& shadowQuality = {},
                             LightingDetail lightingDetail = LightingDetail::full);

    [[nodiscard]] ShadowMapLimits getShadowMapLimits() const;

    // Takes effect in the next frame; maps past a lowered limit are freed as soon as the GPU is done with them, without
    // waiting for it. When there was no memory for a map, a call, also with the same limits, tries again. Throws
    // std::invalid_argument like the constructor. Call between frames, not while one is rendered.
    void setShadowMapLimits(const ShadowMapLimits& limits);

    [[nodiscard]] ShadowQuality getShadowQuality() const;

    // Takes effect in the next frame. A new size or cascade limit frees every map it changes at once, without waiting
    // for the GPU, and maps of the new shape are made as lights need them; pools that had run out of memory try again.
    // Throws std::invalid_argument unless isValidShadowQuality for the device's image limits. Call between frames.
    void setShadowQuality(const ShadowQuality& quality);

    [[nodiscard]] LightingDetail getLightingDetail() const;

    // Takes effect in the next frame. Throws std::invalid_argument for an unknown value.
    void setLightingDetail(LightingDetail detail);

    // Every light submitted in a frame is lit. A directional light, and a point or spot light without a range
    // (Light::setRange), reaches everything, so every pixel pays for it; a light with a range costs by what it reaches
    // (docs/architecture/lighting-and-shadows.md has the figures). A new point or spot light has no range.
    // color, ambient, diffuse and specular of the three create calls are as lights/LightUnits.h defines them. A range set
    // afterwards attenuates all three by the distance in world units, so a ranged light needs a far larger diffuse than a
    // directional one (diffuseForBrightness gives it).
    [[nodiscard]] std::shared_ptr<Light> createPointLight(glm::vec3 position,
                                                          glm::vec3 color,
                                                          float ambient,
                                                          float diffuse,
                                                          float specular = 1.0f);

    [[nodiscard]] std::shared_ptr<Light> createSpotLight(glm::vec3 position,
                                                         glm::vec3 color,
                                                         float ambient,
                                                         float diffuse,
                                                         float specular = 1.0f);

    [[nodiscard]] std::shared_ptr<Light> createDirectionalLight(glm::vec3 direction,
                                                                glm::vec3 color,
                                                                float ambient,
                                                                float diffuse,
                                                                float specular = 1.0f);

    // Lights the views viewMask includes (View::getViewMask). Only casters that share a view with the light shadow it,
    // and every caster shadows a light that keeps the default mask (ViewMask.h, shadowsLight).
    void renderLight(const std::shared_ptr<Light>& light,
                     ViewMask viewMask = {});

    [[nodiscard]] std::shared_ptr<DescriptorSet> getLightingDescriptorSet() const;

    void clearLightsToRender();

    // Chooses the frame's shadow maps and writes them with every submitted light, once per frame, before any view is
    // recorded. The maps go to the casters whose shadows matter most to views, the rendered views (ShadowImpact.h),
    // fading as they come to the limit (LightSelection.h). drawsShadowMaps says whether the frame draws the shadow
    // maps: only then are they lent to lights, since a lent map holds another light's depth until it is drawn. A map
    // moves from one light to another over a fraction of a second, by the time between calls (ShadowFade.h). Without
    // keepsDirectionalShadowMaps, no view wanting them, no directional light has a map and the pool's are freed.
    void update(uint32_t currentFrame,
                std::span<const CameraView> views,
                bool drawsShadowMaps,
                bool keepsDirectionalShadowMaps);

    // For a ray traced frame: builds the trees over the point and spot lights (lights/LightHierarchy.h) into the
    // frame's buffer and names it in the light metadata, which update() leaves saying there is none. Call after update
    // and before the frame is submitted. It does nothing on a device without ray tracing, or while every light has a
    // cull entry (s_lightCulls).
    void prepareLightHierarchy(uint32_t currentFrame);

    // The slots of the views that exist, and of those rendered this frame; before update
    void setViews(const ViewMask live,
                  const ViewMask rendered)
    {
      m_liveViews = live;
      m_renderedViews = rendered;
    }

    // Whether some submitted light does not light the view
    [[nodiscard]] bool leavesLightOut(ViewMask view) const;

    // The masks that the submitted lights cast shadows with in the rendered views, one each, appended to viewMasks
    void appendShadowViewMasks(std::vector<ViewMask>& viewMasks) const;

    // For a ray traced frame: writes the cull mask of each light's shadow rays into the frame's entries. Call after
    // update and before the frame is submitted; update() gives every light the bit all casters have.
    void setShadowCullMasks(uint32_t currentFrame,
                            const RayViewClasses& classes);

    // Orders the frame's point and spot lights for the screen tiles of each of these cameras and writes the lists,
    // which the light tile pass completes (lights/LightTiles.h) and the lighting set binds. Call after update, before the
    // frame records anything that binds the set; with no camera it costs nothing, and in time gives the buffers up.
    void prepareLightTiles(uint32_t currentFrame,
                           std::span<const LightTileCamera> cameras);

    [[nodiscard]] const LightTileBuffers& getLightTileBuffers() const;

    // For a rendered frame that calls no update, having no view: it draws no shadow map, so the next shows its shadows
    // at once
    void skipShadowFrame();

    // A raster view's fog samples the shadow maps in compute, so their barriers must include that stage. Call before
    // the frame's shadow maps are rendered; it stays on, since a later frame must wait for an earlier one's compute
    // reads.
    void sampleShadowMapsInCompute();

    // Records the camera block the lighting shaders read into the frame's buffer: the view's position, its mask, which
    // says what lights it, and where its light tile data starts (getLightTileBuffers), which only a view
    // prepareLightTiles was given reads. Once per view, with the barriers Renderer3D::recordViewUniforms issues around it.
    void recordViewUniforms(const CommandBuffer& commandBuffer,
                            uint32_t currentFrame,
                            glm::vec3 viewPosition,
                            ViewMask viewMask,
                            uint32_t lightTileBase) const;

    // Records the directional lights' shadow array for one view. cascades holds the fit of each light in
    // getShadowedDirectionalLights for that view, in that order (a light without an entry has none fitted). Once per view,
    // with the barriers Renderer3D::recordViewUniforms issues around it; update() does not write it.
    void recordDirectionalShadows(const CommandBuffer& commandBuffer,
                                  uint32_t currentFrame,
                                  std::span<const DirectionalCascades> cascades) const;

    // The point lights submitted since the lights were last cleared, in order
    [[nodiscard]] const std::vector<std::shared_ptr<Light>>& getPointLightsToRender() const;

    // As above, the spot lights
    [[nodiscard]] const std::vector<std::shared_ptr<Light>>& getSpotLightsToRender() const;

    // The directional lights submitted since the lights were last cleared, in order: the ones lit by
    [[nodiscard]] const std::vector<std::shared_ptr<Light>>& getDirectionalLightsToRender() const;

    // The mask the light of a shadow map of this type was submitted with
    [[nodiscard]] ViewMask getShadowViewMask(LightType type,
                                             size_t map) const;

    // Whether a light with a shadow map has a mask that leaves a view out, so that some casters may not shadow it
    [[nodiscard]] bool hasMaskedShadows() const;

    // Whether the point and spot lights submitted so far each have a cull entry (s_lightCulls); past that a traced hit
    // finds its lights in the light hierarchy
    [[nodiscard]] bool lightsFitCullEntries() const;

    // The lights that have a shadow map this frame, entry m being the light of map m: the only ones whose maps are
    // drawn and bound. Valid from update() until the lights are cleared.
    [[nodiscard]] const std::vector<std::shared_ptr<PointLight>>& getShadowedPointLights() const;

    [[nodiscard]] const std::vector<std::shared_ptr<SpotLight>>& getShadowedSpotLights() const;

    [[nodiscard]] const std::vector<std::shared_ptr<DirectionalLight>>& getShadowedDirectionalLights() const;

    // Draws into each face of the cube map of every light in getShadowedPointLights its own entry of pointLightFaceRuns
    // (six per light, in that order, then in face order), and into the map of each light in getShadowedSpotLights its own
    // entry of spotLightRuns, in that order (a light or face without an entry draws nothing). The volume lists are drawn
    // the same way after them, with the volume surface pipelines. The runs' first instances index the draw slots the
    // scene descriptor set (set 0 of the shadow pipelines) binds.
    void renderShadowMaps(const std::shared_ptr<CommandBuffer>& commandBuffer,
                          const std::shared_ptr<PipelineManager>& pipelineManager,
                          const ShadowDrawLists& lists,
                          vk::DescriptorSet sceneDescriptorSet,
                          uint32_t currentFrame) const;

    // Draws into each fitted cascade of the map of each light in getShadowedDirectionalLights (the array every view
    // reuses) its own entry of directionalLightRuns (s_maxShadowCascades per light, so cascade c of the n-th light is entry
    // n * s_maxShadowCascades + c), with the lights in that order and cascades[n] the fit
    // of the n-th (a light, or a cascade past its fitted count, without an entry draws nothing). The volume lists are
    // drawn after each cascade's, with the volume surface pipelines. Once per raster view, from the view's own fit and
    // lists, before the view's passes that sample the maps.
    void renderDirectionalShadowMaps(const std::shared_ptr<CommandBuffer>& commandBuffer,
                                     const std::shared_ptr<PipelineManager>& pipelineManager,
                                     std::span<const std::vector<DrawRun>> directionalLightRuns,
                                     std::span<const std::vector<DrawRun>> volumeDirectionalLightRuns,
                                     std::span<const DirectionalCascades> cascades,
                                     vk::DescriptorSet sceneDescriptorSet,
                                     uint32_t currentFrame) const;

  protected:
    void destroyVulkanObjects() override;

  private:
    vk::raii::DescriptorSetLayout m_lightingDescriptorSetLayout = nullptr;
    std::shared_ptr<DescriptorSet> m_lightingDescriptorSet;

    // One frame's light entries, which grow to the lights submitted (MappedStorageBuffer)
    struct LightBuffers {
      MappedStorageBuffer pointLights;
      MappedStorageBuffer spotLights;
      MappedStorageBuffer directionalLights;
      // Read through its device address, and only made by a ray traced frame
      MappedStorageBuffer lightHierarchy;
    };

    std::vector<LightBuffers> m_lightBuffers;

    std::shared_ptr<UniformBuffer> m_lightMetadataUniform;
    std::shared_ptr<UniformBuffer> m_pointShadowsUniform;
    std::shared_ptr<UniformBuffer> m_spotShadowsUniform;
    std::shared_ptr<UniformBuffer> m_directionalShadowsUniform;
    std::shared_ptr<UniformBuffer> m_cameraUniform;

    // Reused every frame to stage a shadow array before it is copied into its buffer
    std::vector<PointLightShadowUniform> m_pointShadowEntries;
    std::vector<SpotLightShadowUniform> m_spotShadowEntries;

    std::shared_ptr<LightTileBuffers> m_lightTileBuffers;
    LightHierarchy m_lightHierarchy;
    // Reused to hand the lights to the tiles and the hierarchy
    std::vector<LightSphere> m_pointSpheres;
    std::vector<LightSphere> m_spotSpheres;

    // Reused to write the maps' descriptors
    std::vector<vk::DescriptorImageInfo> m_shadowImageInfos;

    std::vector<std::shared_ptr<Light>> m_pointLightsToRender;
    std::vector<std::shared_ptr<Light>> m_spotLightsToRender;
    std::vector<std::shared_ptr<Light>> m_directionalLightsToRender;

    // The shadow maps update() gave a type's submissions
    struct LightShadows {
      // What the frame asks for (assignShadowMaps), and what it shows of that (ShadowFade)
      ShadowMapAssignment target {};
      ShadowMapAssignment maps {};
      // How many maps the casters could use if the views saw them all
      size_t wantedMaps = 0;
      ShadowFade fade {};
      // The mask of each submitted light of the type, in submission order
      std::vector<ViewMask> viewMasks {};
    };

    // The view slots setViews gave
    ViewMask m_liveViews;
    ViewMask m_renderedViews;

    LightShadows m_pointLights;
    LightShadows m_spotLights;
    LightShadows m_directionalLights;
    std::vector<std::shared_ptr<PointLight>> m_shadowedPointLights;
    std::vector<std::shared_ptr<SpotLight>> m_shadowedSpotLights;
    std::vector<std::shared_ptr<DirectionalLight>> m_shadowedDirectionalLights;

    // What the device can bind, which the descriptor set and the shadow arrays are sized for
    ShadowMapLimits m_maxShadowMaps;
    ShadowMapLimits m_shadowMapLimits;
    // Shared with every light, which sizes its map by it
    std::shared_ptr<ShadowQuality> m_shadowQuality = std::make_shared<ShadowQuality>();
    LightingDetail m_lightingDetail = LightingDetail::full;
    ShadowMapPool m_pointShadowMaps;
    ShadowMapPool m_spotShadowMaps;
    ShadowMapPool m_directionalShadowMaps;

    // Reused by update(), so that a warm frame allocates nothing
    ShadowMapScratch m_shadowMapScratch;

    // When update() last ran, which its fades go by
    std::chrono::steady_clock::time_point m_previousUpdate;

    // The stages that sample the shadow maps
    vk::PipelineStageFlags2 m_shadowSampleStages = vk::PipelineStageFlagBits2::eFragmentShader;

    std::vector<vk::raii::DescriptorPool> m_descriptorPools;
    uint32_t m_descriptorPoolSize = 30;
    uint32_t m_currentDescriptorPoolSize = 0;

    vk::raii::Sampler m_shadowMapSampler = nullptr;

    // The point lights' maps hold reversed depth, so they compare the other way
    vk::raii::Sampler m_pointShadowMapSampler = nullptr;

    void createUniforms();

    void createDescriptorSet();

    // Gives the lights a shadow map, maxMaps at most, faded over seconds, and their maps from pool
    template <typename ShadowedLight>
    void chooseShadows(const std::vector<std::shared_ptr<Light>>& lights,
                       std::span<const CameraView> views,
                       size_t maxMaps,
                       float seconds,
                       LightShadows& shadows,
                       std::vector<std::shared_ptr<ShadowedLight>>& shadowed,
                       ShadowMapPool& pool);

    // Sets shadows' maps among the lights
    void assignMaps(const std::vector<std::shared_ptr<Light>>& lights,
                    std::span<const CameraView> views,
                    size_t maxMaps,
                    float seconds,
                    LightShadows& shadows);

    // Since the update before, in seconds and at most a tenth of one
    [[nodiscard]] float secondsSinceUpdate();

    [[nodiscard]] const LightShadows& shadowsOfType(LightType type) const;

    // Every type's next shadows are shown without a fade
    void resetShadowFades();

    void updateUniforms(uint32_t currentFrame);

    // Makes the frame's light buffers hold the submitted lights; returns whether one was replaced
    [[nodiscard]] bool reserveLightBuffers(uint32_t currentFrame);

    // Points the frame's set at its light buffers
    void writeLightBufferDescriptors(uint32_t currentFrame) const;

    // Points the frame's set at its light tile buffer
    void writeLightTileDescriptor(uint32_t currentFrame) const;

    // Fills m_pointSpheres and m_spotSpheres with the point and spot lights, in their buffers' order
    void gatherLightSpheres();

    void updatePointLightUniforms(uint32_t currentFrame);

    // Binds the first count maps of the pool, in order, to the sampler array at binding
    void writeShadowMaps(uint32_t currentFrame,
                         uint32_t binding,
                         vk::Sampler sampler,
                         const ShadowMapPool& pool,
                         size_t count);

    void updateSpotLightUniforms(uint32_t currentFrame);

    void updateDirectionalLightUniforms(uint32_t currentFrame);

    void createShadowMapSampler();

    void renderPointLightShadowMaps(const std::shared_ptr<CommandBuffer>& commandBuffer,
                                    const std::shared_ptr<PipelineManager>& pipelineManager,
                                    std::span<const std::vector<DrawRun>> faceRuns,
                                    std::span<const std::vector<DrawRun>> volumeFaceRuns,
                                    vk::DescriptorSet sceneDescriptorSet,
                                    uint32_t currentFrame) const;

    void renderSpotLightShadowMaps(const std::shared_ptr<CommandBuffer>& commandBuffer,
                                   const std::shared_ptr<PipelineManager>& pipelineManager,
                                   std::span<const std::vector<DrawRun>> spotLightRuns,
                                   std::span<const std::vector<DrawRun>> volumeSpotLightRuns,
                                   vk::DescriptorSet sceneDescriptorSet,
                                   uint32_t currentFrame) const;

    void createDescriptorPool();

    [[nodiscard]] vk::DescriptorPool getDescriptorPool();

    // The metadata's counts of lights, the rest zero
    [[nodiscard]] LightMetadataUniform lightCounts() const;

    void updateLightMetadataUniform(uint32_t currentFrame);

    void transitionShadowMapForRendering(const std::shared_ptr<CommandBuffer>& commandBuffer,
                                         const ImageResource& shadowMap) const;

    // Begins rendering into the depth view, cleared to clearDepth, and sets the viewport and scissor to its extent
    static void beginShadowRendering(const std::shared_ptr<CommandBuffer>& commandBuffer,
                                     vk::ImageView depthView,
                                     vk::Extent2D extent,
                                     float clearDepth);

    void transitionShadowMapForSampling(const std::shared_ptr<CommandBuffer>& commandBuffer,
                                        const ImageResource& shadowMap) const;
  };

} // namespace vke

#endif //VKE_LIGHTINGMANAGER_H
