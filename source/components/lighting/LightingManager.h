#ifndef VKE_LIGHTINGMANAGER_H
#define VKE_LIGHTINGMANAGER_H

#include "components/logicalDevice/DeviceObject.h"
#include "components/pipelines/uniformBuffers/MappedStorageBuffer.h"
#include "components/renderingManager/renderer3D/DrawRun.h"
#include "lights/DirectionalShadow.h"
#include "lights/LightHierarchy.h"
#include "lights/LightSelection.h"
#include "lights/LightTiles.h"
#include "lights/LightUniforms.h"
#include "lights/ShadowFade.h"
#include "lights/ShadowImpact.h"
#include "lights/ShadowMapLimits.h"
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
    // Throws std::invalid_argument for limits past what the device can bind (GpuCapabilities::maxShadowMaps)
    explicit LightingManager(std::shared_ptr<LogicalDevice> logicalDevice,
                             const ShadowMapLimits& shadowMapLimits = {});

    [[nodiscard]] ShadowMapLimits getShadowMapLimits() const;

    // Takes effect in the next frame; maps past a lowered limit are freed as soon as the GPU is done with them, without
    // waiting for it. When there was no memory for a map, a call, also with the same limits, tries again. Throws
    // std::invalid_argument like the constructor. Call between frames, not while one is rendered.
    void setShadowMapLimits(const ShadowMapLimits& limits);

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

    // At most 4 directional lights are used per frame, the brightest (see update).
    [[nodiscard]] std::shared_ptr<Light> createDirectionalLight(glm::vec3 direction,
                                                                glm::vec3 color,
                                                                float ambient,
                                                                float diffuse,
                                                                float specular = 1.0f);

    void renderLight(const std::shared_ptr<Light>& light);

    [[nodiscard]] std::shared_ptr<DescriptorSet> getLightingDescriptorSet() const;

    void clearLightsToRender();

    // Chooses the frame's lights and shadow maps and writes them, once per frame, before any view is recorded. Of more
    // lights of a type than it holds, the ones brightest at the nearest camera of views (the rendered views) are used,
    // fading out as they come to the cut (LightSelection.h). The shadow maps go to the casters whose shadows matter most
    // to the views (ShadowImpact.h). drawsShadowMaps says whether the frame draws the shadow maps: only then are they
    // lent to lights, since a lent map holds another light's depth until it is drawn. A map moves from one light to
    // another over a fraction of a second, by the time between calls (ShadowFade.h).
    void update(uint32_t currentFrame,
                std::span<const CameraView> views,
                bool drawsShadowMaps);

    // For a ray traced frame: builds the trees over the lit point and spot lights (lights/LightHierarchy.h) into the
    // frame's buffer and names it in the light metadata, which update() leaves saying there is none. Call after update
    // and before the frame is submitted. It does nothing on a device without ray tracing, or while every lit light has
    // a cull entry (s_lightCulls).
    void prepareLightHierarchy(uint32_t currentFrame);

    // Orders the frame's lit point and spot lights for the screen tiles of each of these cameras and writes the lists,
    // which the light tile pass completes (lights/LightTiles.h) and the lighting set binds. Call after update, before the
    // frame records anything that binds the set; with no camera it costs nothing, and in time gives the buffers up.
    void prepareLightTiles(uint32_t currentFrame,
                           std::span<const LightTileCamera> cameras);

    [[nodiscard]] const LightTileBuffers& getLightTileBuffers() const;

    // For a rendered frame that calls no update, having no view: it draws no shadow map, so the next shows its shadows
    // at once
    void skipShadowFrame();

    // The fog samples the shadow maps in compute, so their barriers must include that stage. Call before the frame's
    // shadow maps are rendered; it stays on, since a later frame must wait for an earlier one's compute reads.
    void sampleShadowMapsInCompute();

    // Records the camera block the lighting shaders read into the frame's buffer: the view's position and where its
    // light tile data starts (getLightTileBuffers), which only a view prepareLightTiles was given reads. Once per view,
    // with the barriers Renderer3D::recordViewUniforms issues around it.
    void recordViewUniforms(const CommandBuffer& commandBuffer,
                            uint32_t currentFrame,
                            glm::vec3 viewPosition,
                            uint32_t lightTileBase) const;

    // Records the directional lights' shadow array for one view. cascades holds the fit of each light in
    // getShadowedDirectionalLights for that view, in that order (a light without an entry has none fitted). Once per view,
    // with the barriers Renderer3D::recordViewUniforms issues around it; update() does not write it.
    void recordDirectionalShadows(const CommandBuffer& commandBuffer,
                                  uint32_t currentFrame,
                                  std::span<const DirectionalCascades> cascades);

    // The directional lights chosen by update(), in submission order, the ones drawn and lit by. Empty before it.
    [[nodiscard]] const std::vector<std::shared_ptr<Light>>& getDirectionalLightsToRender() const;

    // The lights that have a shadow map this frame, entry m being the light of map m (see
    // LightSelection.h): the only ones whose maps are drawn and bound. Valid from update() until the lights are cleared.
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
                                     vk::DescriptorSet sceneDescriptorSet) const;

  protected:
    void destroyVulkanObjects() override;

  private:
    vk::raii::DescriptorSetLayout m_lightingDescriptorSetLayout = nullptr;
    std::shared_ptr<DescriptorSet> m_lightingDescriptorSet;

    // One frame's light entries, which grow to the lights in use (MappedStorageBuffer)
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
    std::vector<DirectionalLightShadowUniform> m_directionalShadowEntries;

    std::shared_ptr<LightTileBuffers> m_lightTileBuffers;
    LightHierarchy m_lightHierarchy;
    // Reused to hand the lit lights to the tiles and the hierarchy
    std::vector<LightSphere> m_pointSpheres;
    std::vector<LightSphere> m_spotSpheres;

    // Reused to write the maps' descriptors
    std::vector<vk::DescriptorImageInfo> m_shadowImageInfos;

    std::vector<std::shared_ptr<Light>> m_pointLightsToRender;
    std::vector<std::shared_ptr<Light>> m_spotLightsToRender;
    std::vector<std::shared_ptr<Light>> m_directionalLightsToRender;

    // What update() chose of a type's submissions
    struct ChosenLights {
      // The most lights of the type that are lit
      size_t slots = 0;
      // The submissions lit, and their strengths, in the order of the light buffer
      LightChoice choice {};
      std::vector<std::shared_ptr<Light>> lights {};
      // What the frame asks for (assignShadowMaps), and what it shows of that (ShadowFade)
      ShadowMapAssignment target {};
      ShadowMapAssignment shadows {};
      // How many maps the casters could use if the views saw them all
      size_t wantedMaps = 0;
      ShadowFade fade {};
      bool reportedLimit = false;
    };

    ChosenLights m_pointLights;
    ChosenLights m_spotLights;
    ChosenLights m_directionalLights;
    std::vector<std::shared_ptr<PointLight>> m_shadowedPointLights;
    std::vector<std::shared_ptr<SpotLight>> m_shadowedSpotLights;
    std::vector<std::shared_ptr<DirectionalLight>> m_shadowedDirectionalLights;

    // What the device can bind, which the descriptor set and the shadow arrays are sized for
    ShadowMapLimits m_maxShadowMaps;
    ShadowMapLimits m_shadowMapLimits;
    ShadowMapPool m_pointShadowMaps;
    ShadowMapPool m_spotShadowMaps;
    ShadowMapPool m_directionalShadowMaps;

    // Reused by update(), so that a warm frame allocates nothing
    std::vector<float> m_scores;
    std::vector<uint32_t> m_choiceScratch;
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

    // Fills m_scores with each light's score: its best over the views, or its brightness for directional lights
    void scoreLights(const std::vector<std::shared_ptr<Light>>& submitted,
                     std::span<const CameraView> views);

    // Fills chosen with the lights and strengths, going by m_scores when there are more than its slots
    void chooseType(const std::vector<std::shared_ptr<Light>>& submitted,
                    ChosenLights& chosen,
                    const char* type);

    // chooseType, then the lights that get a shadow map, maxMaps at most, faded over seconds, and their maps from pool
    template <typename ShadowedLight>
    void chooseShadowedType(const std::vector<std::shared_ptr<Light>>& submitted,
                            std::span<const CameraView> views,
                            size_t maxMaps,
                            float seconds,
                            ChosenLights& chosen,
                            std::vector<std::shared_ptr<ShadowedLight>>& shadowed,
                            ShadowMapPool& pool);

    // Sets chosen's shadows, among the lit submitted lights
    void assignMaps(const std::vector<std::shared_ptr<Light>>& submitted,
                    std::span<const CameraView> views,
                    std::span<const uint32_t> lit,
                    size_t maxMaps,
                    float seconds,
                    ChosenLights& chosen);

    // Since the update before, in seconds and at most a tenth of one
    [[nodiscard]] float secondsSinceUpdate();

    // Every type's next shadows are shown without a fade
    void resetShadowFades();

    void updateUniforms(uint32_t currentFrame);

    // Makes the frame's light buffers hold the chosen lights; returns whether one was replaced
    [[nodiscard]] bool reserveLightBuffers(uint32_t currentFrame);

    // Points the frame's set at its light buffers
    void writeLightBufferDescriptors(uint32_t currentFrame) const;


    // Points the frame's set at its light tile buffer
    void writeLightTileDescriptor(uint32_t currentFrame) const;

    // Fills m_pointSpheres and m_spotSpheres with the lit lights, in their buffers' order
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
                                    vk::DescriptorSet sceneDescriptorSet) const;

    void renderSpotLightShadowMaps(const std::shared_ptr<CommandBuffer>& commandBuffer,
                                   const std::shared_ptr<PipelineManager>& pipelineManager,
                                   std::span<const std::vector<DrawRun>> spotLightRuns,
                                   std::span<const std::vector<DrawRun>> volumeSpotLightRuns,
                                   vk::DescriptorSet sceneDescriptorSet,
                                   uint32_t currentFrame) const;

    void createDescriptorPool();

    [[nodiscard]] vk::DescriptorPool getDescriptorPool();

    // The metadata's counts of lit lights, the rest zero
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
