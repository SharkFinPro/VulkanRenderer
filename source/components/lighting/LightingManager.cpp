#include <array>
#include <type_traits>
#include "LightingManager.h"
#include "lights/DirectionalLight.h"
#include "lights/Light.h"
#include "lights/LightCull.h"
#include "lights/PointLight.h"
#include "lights/SpotLight.h"
#include "components/assets/objects/Mesh.h"
#include "components/assets/objects/Model.h"
#include "components/commandBuffer/CommandBuffer.h"
#include "components/logicalDevice/LogicalDevice.h"
#include "components/physicalDevice/PhysicalDevice.h"
#include "components/pipelines/descriptorSets/DescriptorSet.h"
#include "components/pipelines/pipelineManager/PipelineManager.h"
#include "components/pipelines/uniformBuffers/UniformBuffer.h"
#include "components/profiler/Profiler.h"
#include "components/renderingManager/ImageResource.h"
#include "components/renderingManager/renderer3D/DrawRun.h"
#include "utilities/RequireArgument.h"
#include <glm/geometric.hpp>
#include <glm/trigonometric.hpp>

#include <algorithm>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>

namespace {

  // One instanced draw per run; the runs' first instances index the draw slots the shadow shaders read. The scene set is
  // bound by the caller.
  void drawShadowCasters(const std::shared_ptr<vke::CommandBuffer>& commandBuffer,
                         const std::span<const vke::DrawRun> runs)
  {
    for (const vke::DrawRun& run : runs)
    {
      run.model->draw(commandBuffer, run.firstInstance, run.instanceCount);
    }
  }

  // The same for volume surface chunks, which draw meshes
  void drawVolumeShadowCasters(const std::shared_ptr<vke::CommandBuffer>& commandBuffer,
                               const std::span<const vke::DrawRun> runs)
  {
    for (const vke::DrawRun& run : runs)
    {
      run.mesh->draw(commandBuffer, run.firstInstance, run.instanceCount);
    }
  }

  // The light and shadow storage buffers are allocated once at their fixed capacities
  // and never resized, so the descriptor sets that reference them are written once and stay valid
  // for in-flight frames.

  // m_lightUniformScratch is plain operator new storage, which is only aligned to the default new alignment.
  static_assert(alignof(vke::PointLightUniform) <= __STDCPP_DEFAULT_NEW_ALIGNMENT__ &&
                alignof(vke::SpotLightUniform) <= __STDCPP_DEFAULT_NEW_ALIGNMENT__ &&
                alignof(vke::DirectionalLightUniform) <= __STDCPP_DEFAULT_NEW_ALIGNMENT__,
                "light uniforms need over-aligned scratch storage");
  static_assert(std::is_trivially_copyable_v<vke::PointLightUniform> && std::is_trivially_copyable_v<vke::SpotLightUniform> &&
                std::is_trivially_copyable_v<vke::DirectionalLightUniform>);

  // The lit fragment shaders, and the fog's compute pass
  constexpr vk::ShaderStageFlags shadedStages = vk::ShaderStageFlagBits::eFragment | vk::ShaderStageFlagBits::eCompute;

  constexpr vk::DescriptorSetLayoutBinding lightMetadataLayout {
    .binding = 0,
    .descriptorType = vk::DescriptorType::eUniformBuffer,
    .descriptorCount = 1,
    .stageFlags = shadedStages | vk::ShaderStageFlagBits::eClosestHitKHR
  };

  constexpr vk::DescriptorSetLayoutBinding pointLightsLayout {
    .binding = 1,
    .descriptorType = vk::DescriptorType::eStorageBuffer,
    .descriptorCount = 1,
    .stageFlags = shadedStages | vk::ShaderStageFlagBits::eClosestHitKHR
  };

  constexpr vk::DescriptorSetLayoutBinding spotLightsLayout {
    .binding = 2,
    .descriptorType = vk::DescriptorType::eStorageBuffer,
    .descriptorCount = 1,
    .stageFlags = shadedStages | vk::ShaderStageFlagBits::eClosestHitKHR
  };

  constexpr vk::DescriptorSetLayoutBinding cameraLayout {
    .binding = 3,
    .descriptorType = vk::DescriptorType::eUniformBuffer,
    .descriptorCount = 1,
    .stageFlags = shadedStages | vk::ShaderStageFlagBits::eClosestHitKHR
  };

  constexpr vk::DescriptorSetLayoutBinding directionalLightsLayout {
    .binding = 6,
    .descriptorType = vk::DescriptorType::eStorageBuffer,
    .descriptorCount = 1,
    .stageFlags = shadedStages | vk::ShaderStageFlagBits::eClosestHitKHR
  };

  // The shadow arrays are read by the lookups alone, like the maps
  constexpr vk::DescriptorSetLayoutBinding pointShadowsLayout {
    .binding = 8,
    .descriptorType = vk::DescriptorType::eStorageBuffer,
    .descriptorCount = 1,
    .stageFlags = shadedStages
  };

  constexpr vk::DescriptorSetLayoutBinding spotShadowsLayout {
    .binding = 9,
    .descriptorType = vk::DescriptorType::eStorageBuffer,
    .descriptorCount = 1,
    .stageFlags = shadedStages
  };

  constexpr vk::DescriptorSetLayoutBinding directionalShadowsLayout {
    .binding = 10,
    .descriptorType = vk::DescriptorType::eStorageBuffer,
    .descriptorCount = 1,
    .stageFlags = shadedStages
  };

  constexpr vk::DescriptorSetLayoutBinding shadowMapLayout(const uint32_t binding,
                                                           const uint32_t maps)
  {
    return {
      .binding = binding,
      .descriptorType = vk::DescriptorType::eCombinedImageSampler,
      .descriptorCount = maps,
      .stageFlags = shadedStages
    };
  }

  // The maps' arrays are as long as the most maps the device can bind
  constexpr std::array<vk::DescriptorSetLayoutBinding, 11> lightingLayoutBindings(const vke::ShadowMapLimits& maps)
  {
    return {
      lightMetadataLayout,
      pointLightsLayout,
      spotLightsLayout,
      cameraLayout,
      shadowMapLayout(4, maps.spotLights),
      shadowMapLayout(5, maps.pointLights),
      directionalLightsLayout,
      shadowMapLayout(7, maps.directionalLights),
      pointShadowsLayout,
      spotShadowsLayout,
      directionalShadowsLayout
    };
  }

  // The entries of a shadow map array past the maps in use are unwritten, or still name a map that was freed since, while
  // a frame in flight has the set bound. No lookup reads them, which partially bound makes valid.
  constexpr auto lightingBindingFlags = [] {
    constexpr auto bindings = lightingLayoutBindings({});
    std::array<vk::DescriptorBindingFlags, bindings.size()> flags {};

    for (size_t i = 0; i < flags.size(); ++i)
    {
      if (bindings[i].descriptorType == vk::DescriptorType::eCombinedImageSampler)
      {
        flags[i] = vk::DescriptorBindingFlagBits::ePartiallyBound;
      }
    }

    return flags;
  }();

  // The directional shadow array is recorded with one vkCmdUpdateBuffer
  static_assert(sizeof(vke::DirectionalLightShadowUniform) * vke::s_shadowMapCeiling.directionalLights <= 65536);

}

namespace {

  // Binding 0 of the light set. The counts come first, and a shader may declare only them (the other shaders do).
  // The cull arrays are the position and squared range of every light, packed so a ray tracing hit shader tests all of
  // a type's lights from the constant cache, 16 bytes a light, instead of one cache line a light of the storage buffer
  // (std140: the arrays start at 16). A light reaches a point when its squared distance is below the squared range, so
  // a light without a range (0) carries the largest float, and an unused (zeroed) entry reaches nowhere.
  struct LightMetadataUniform {
    int numPointLights;
    int numSpotLights;
    int numDirectionalLights;
    int padding;
    std::array<glm::vec4, vke::s_maxLightsPerType> pointLightCull;
    std::array<glm::vec4, vke::s_maxLightsPerType> spotLightCull;
  };

  static_assert(offsetof(LightMetadataUniform, pointLightCull) == 16 &&
                offsetof(LightMetadataUniform, spotLightCull) == 16 + vke::s_maxLightsPerType * sizeof(glm::vec4) &&
                sizeof(LightMetadataUniform) <= 65536);

  using CameraUniform = glm::vec3;

  glm::vec4 makeLightCull(const vke::Light& light)
  {
    const float range = light.getRange();

    return glm::vec4(light.getPosition(), vke::cullRangeSquared(range));
  }

  float brightnessOf(const vke::Light& light)
  {
    const glm::vec3 color = light.getColor();

    return vke::lightBrightness(color.r, color.g, color.b, light.getAmbient(), light.getDiffuse(), light.getSpecular());
  }

  // Fades a light out: the intensities and not the color, which the shadowed ambient does not use
  template <typename Uniform>
  void dim(Uniform& uniform,
           const float strength)
  {
    uniform.ambient *= strength;
    uniform.diffuse *= strength;
    uniform.specular *= strength;
  }

  // The uniforms of the chosen point or spot lights, with their shadow maps
  template <typename Uniform>
  void fillLightUniforms(Uniform* uniforms,
                         const std::vector<std::shared_ptr<vke::Light>>& lights,
                         const std::array<float, vke::s_maxLightsPerType>& strengths,
                         const vke::ShadowMapAssignment& shadows)
  {
    for (size_t i = 0; i < lights.size(); ++i)
    {
      uniforms[i] = std::get<Uniform>(lights[i]->getUniform());
      dim(uniforms[i], strengths[i]);

      if (const int32_t map = shadows.mapOf[i]; map >= 0)
      {
        uniforms[i].shadowMapIndex = map;
      }
    }
  }

  // Writes entry m of a shadow array for the light of map m; only the lights with a map need one
  template <typename Uniform, typename ShadowedLight>
  void writeShadowEntries(const vke::UniformBuffer& buffer,
                          const uint32_t currentFrame,
                          const std::vector<std::shared_ptr<ShadowedLight>>& shadowed,
                          const vke::ShadowMapAssignment& shadows)
  {
    if (shadowed.empty())
    {
      return;
    }

    // A map in use belongs to a lit light
    std::array<Uniform, vke::s_maxLightsPerType> entries {};

    for (size_t map = 0; map < shadowed.size(); ++map)
    {
      entries[map] = shadowed[map]->getShadowUniform(shadows.strengthOf[shadows.lightOf[map]]);
    }

    buffer.update(currentFrame, entries.data(), sizeof(Uniform) * shadowed.size());
  }

}

namespace vke {

  LightingManager::LightingManager(std::shared_ptr<LogicalDevice> logicalDevice,
                                   const ShadowMapLimits& shadowMapLimits)
    : DeviceObject(std::move(logicalDevice)),
      m_maxShadowMaps(m_logicalDevice->getPhysicalDevice()->getMaxShadowMaps()),
      m_pointShadowMaps({ .size = Light::s_shadowMapSize, .isCubeMap = true }, "point"),
      m_spotShadowMaps({ .size = Light::s_shadowMapSize }, "spot"),
      m_directionalShadowMaps({ .size = DirectionalLight::s_shadowMapSize, .layerCount = s_maxShadowCascades },
                              "directional")
  {
    setShadowMapLimits(shadowMapLimits);

    createDescriptorPool();

    createUniforms();

    createDescriptorSet();

    createShadowMapSampler();
  }

  void LightingManager::destroyVulkanObjects()
  {
    clearLightsToRender();

    const auto shutDown = [](const auto& object) {
      if (object)
      {
        object->shutdown();
      }
    };

    // The set before the pools it was allocated from, which also free its sets
    shutDown(m_lightingDescriptorSet);
    m_lightingDescriptorSetLayout.clear();
    shutDown(m_lightMetadataUniform);
    shutDown(m_spotLightsUniform);
    shutDown(m_pointLightsUniform);
    shutDown(m_directionalLightsUniform);
    shutDown(m_pointShadowsUniform);
    shutDown(m_spotShadowsUniform);
    shutDown(m_directionalShadowsUniform);
    shutDown(m_cameraUniform);

    m_directionalShadowMaps.release();
    m_spotShadowMaps.release();
    m_pointShadowMaps.release();

    m_descriptorPools.clear();
    m_pointShadowMapSampler.clear();
    m_shadowMapSampler.clear();
  }

  ShadowMapLimits LightingManager::getShadowMapLimits() const
  {
    return m_shadowMapLimits;
  }

  void LightingManager::setShadowMapLimits(const ShadowMapLimits& limits)
  {
    requireActive("LightingManager::setShadowMapLimits");

    if (!isValidShadowMapLimits(limits, m_maxShadowMaps))
    {
      throw std::invalid_argument("LightingManager::setShadowMapLimits: at most " +
                                  std::to_string(m_maxShadowMaps.pointLights) + " point, " +
                                  std::to_string(m_maxShadowMaps.spotLights) + " spot and " +
                                  std::to_string(m_maxShadowMaps.directionalLights) +
                                  " directional maps on this device");
    }

    // New limits take effect at once
    if (limits.pointLights != m_shadowMapLimits.pointLights || limits.spotLights != m_shadowMapLimits.spotLights ||
        limits.directionalLights != m_shadowMapLimits.directionalLights)
    {
      resetShadowFades();
    }

    m_shadowMapLimits = limits;

    m_pointShadowMaps.limit(*m_logicalDevice, limits.pointLights);
    m_spotShadowMaps.limit(*m_logicalDevice, limits.spotLights);
    m_directionalShadowMaps.limit(*m_logicalDevice, limits.directionalLights);
  }

  std::shared_ptr<Light> LightingManager::createPointLight(const glm::vec3 position,
                                                           const glm::vec3 color,
                                                           const float ambient,
                                                           const float diffuse,
                                                           const float specular)
  {
    requireActive("LightingManager::createPointLight");

    CommonLightData commonLightData {
      .position = position,
      .color = color,
      .ambient = ambient,
      .diffuse = diffuse,
      .specular = specular
    };

    auto light = std::make_shared<PointLight>(
      m_logicalDevice,
      commonLightData
    );

    return light;
  }

  std::shared_ptr<Light> LightingManager::createSpotLight(const glm::vec3 position,
                                                          const glm::vec3 color,
                                                          const float ambient,
                                                          const float diffuse,
                                                          const float specular)
  {
    requireActive("LightingManager::createSpotLight");

    CommonLightData commonLightData {
      .position = position,
      .color = color,
      .ambient = ambient,
      .diffuse = diffuse,
      .specular = specular
    };

    auto light = std::make_shared<SpotLight>(
      m_logicalDevice,
      commonLightData
    );

    return light;
  }

  std::shared_ptr<Light> LightingManager::createDirectionalLight(const glm::vec3 direction,
                                                                 const glm::vec3 color,
                                                                 const float ambient,
                                                                 const float diffuse,
                                                                 const float specular)
  {
    requireActive("LightingManager::createDirectionalLight");

    CommonLightData commonLightData {
      .position = glm::vec3(0.0f),
      .color = color,
      .ambient = ambient,
      .diffuse = diffuse,
      .specular = specular
    };

    auto light = std::make_shared<DirectionalLight>(
      m_logicalDevice,
      commonLightData,
      direction
    );

    return light;
  }

  void LightingManager::renderLight(const std::shared_ptr<Light>& light)
  {
    requireArgument(light, "LightingManager::renderLight", "light");

    const auto lightType = light->getLightType();

    if (lightType == LightType::spotLight)
    {
      m_spotLightsToRender.push_back(light);
    }
    else if (lightType == LightType::pointLight)
    {
      m_pointLightsToRender.push_back(light);
    }
    else if (lightType == LightType::directionalLight)
    {
      m_directionalLightsToRender.push_back(light);
    }
  }

  std::shared_ptr<DescriptorSet> LightingManager::getLightingDescriptorSet() const
  {
    requireActive("LightingManager::getLightingDescriptorSet");

    return m_lightingDescriptorSet;
  }

  void LightingManager::clearLightsToRender()
  {
    m_pointLightsToRender.clear();
    m_spotLightsToRender.clear();
    m_directionalLightsToRender.clear();

    for (ChosenLights* chosen : { &m_pointLights, &m_spotLights, &m_directionalLights })
    {
      chosen->lights.clear();
      chosen->shadows = {};
    }

    m_shadowedPointLights.clear();
    m_shadowedSpotLights.clear();
    m_shadowedDirectionalLights.clear();
  }

  void LightingManager::update(const uint32_t currentFrame,
                               const std::span<const CameraView> views,
                               const bool drawsShadowMaps)
  {
    requireActive("LightingManager::update");

    const ShadowMapLimits limits = drawsShadowMaps ? m_shadowMapLimits : ShadowMapLimits{ 0, 0, 0 };
    const float seconds = secondsSinceUpdate();

    chooseShadowedType<s_maxLightsPerType>(m_pointLightsToRender, views, limits.pointLights, seconds, m_pointLights,
                                           m_shadowedPointLights, m_pointShadowMaps);
    chooseShadowedType<s_maxLightsPerType>(m_spotLightsToRender, views, limits.spotLights, seconds, m_spotLights,
                                           m_shadowedSpotLights, m_spotShadowMaps);
    chooseShadowedType<s_maxDirectionalLights>(m_directionalLightsToRender, views, limits.directionalLights, seconds,
                                               m_directionalLights, m_shadowedDirectionalLights,
                                               m_directionalShadowMaps);

    updateUniforms(currentFrame);
  }

  void LightingManager::skipShadowFrame()
  {
    requireActive("LightingManager::skipShadowFrame");

    resetShadowFades();
  }

  float LightingManager::secondsSinceUpdate()
  {
    const auto now = std::chrono::steady_clock::now();
    const float seconds = std::chrono::duration<float>(now - m_previousUpdate).count();
    m_previousUpdate = now;

    return std::clamp(seconds, 0.0f, 0.1f);
  }

  void LightingManager::resetShadowFades()
  {
    for (ChosenLights* chosen : { &m_pointLights, &m_spotLights, &m_directionalLights })
    {
      chosen->fade.reset();
    }
  }

  namespace {

    ShadowVolume shadowVolumeOf(const Light& light)
    {
      if (light.getLightType() != LightType::spotLight)
      {
        return { light.getPosition(), light.getEffectiveShadowRange() };
      }

      const auto& spot = static_cast<const SpotLight&>(light);

      return spotShadowVolume(spot.getPosition(), spot.getDirection(), spot.getEffectiveShadowRange(), spot.getRange(),
                              glm::radians(spot.getConeAngle()));
    }

    // How much the light's shadows matter to the views
    float shadowImpactOf(const Light& light,
                         const std::span<const CameraView> views)
    {
      // Reaches everything the views see
      if (light.getLightType() == LightType::directionalLight)
      {
        return lightScore(brightnessOf(light), 0.0f);
      }

      return shadowImpact(brightnessOf(light), light.getRange(), shadowVolumeOf(light), light.getPosition(), views);
    }

  } // namespace

  void LightingManager::scoreLights(const std::vector<std::shared_ptr<Light>>& submitted,
                                    const std::span<const CameraView> views)
  {
    m_scores.resize(submitted.size());

    for (size_t i = 0; i < submitted.size(); ++i)
    {
      const Light& light = *submitted[i];

      // As bright everywhere
      if (light.getLightType() == LightType::directionalLight)
      {
        m_scores[i] = lightScore(brightnessOf(light), 0.0f);
        continue;
      }

      const glm::vec3 position = light.getPosition();

      m_scores[i] = bestLightScore(brightnessOf(light), views, [position](const CameraView& view) {
        return glm::distance(view.position, position);
      });
    }
  }

  template <size_t Slots>
  LightChoice<Slots> LightingManager::chooseType(const std::vector<std::shared_ptr<Light>>& submitted,
                                                 ChosenLights& chosen,
                                                 const char* type)
  {
    if (submitted.size() > Slots && !chosen.reportedLimit)
    {
      chosen.reportedLimit = true;
      std::cerr << "More than " << Slots << ' ' << type
                << " lights in a frame; the brightest at the camera are used" << std::endl;
    }

    // Only the size is read unless there are more lights than slots
    m_scores.resize(submitted.size());
    const LightChoice<Slots> choice = chooseLights<Slots>(m_scores, m_choiceScratch);

    chosen.lights.clear();

    for (uint32_t slot = 0; slot < choice.count; ++slot)
    {
      chosen.lights.push_back(submitted[choice.lights[slot]]);
      chosen.strengths[slot] = choice.strengths[slot];
    }

    return choice;
  }

  template <size_t Slots, typename ShadowedLight>
  void LightingManager::chooseShadowedType(const std::vector<std::shared_ptr<Light>>& submitted,
                                           const std::span<const CameraView> views,
                                           const size_t maxMaps,
                                           const float seconds,
                                           ChosenLights& chosen,
                                           std::vector<std::shared_ptr<ShadowedLight>>& shadowed,
                                           ShadowMapPool& pool)
  {
    if (submitted.size() > Slots)
    {
      scoreLights(submitted, views);
    }

    const auto choice = chooseType<Slots>(submitted, chosen, pool.getType());
    const auto lit = std::span<const uint32_t>(choice.lights).first(choice.count);

    pool.startFrame();
    assignMaps(submitted, views, lit, std::min(maxMaps, pool.getMost()), seconds, chosen);
    pool.lend(m_logicalDevice, chosen.shadows.count, chosen.wantedMaps);

    // There was no memory for all of them: the maps there are go to the lights of most impact
    if (chosen.shadows.count > pool.getMost())
    {
      chosen.fade.reset();
      assignMaps(submitted, views, lit, pool.getMost(), seconds, chosen);
    }

    shadowed.clear();

    for (uint32_t map = 0; map < chosen.shadows.count; ++map)
    {
      // renderLight sorted the lights by type, so the cast is exact
      shadowed.push_back(std::static_pointer_cast<ShadowedLight>(chosen.lights[chosen.shadows.lightOf[map]]));
    }
  }

  void LightingManager::assignMaps(const std::vector<std::shared_ptr<Light>>& submitted,
                                   const std::span<const CameraView> views,
                                   const std::span<const uint32_t> lit,
                                   const size_t maxMaps,
                                   const float seconds,
                                   ChosenLights& chosen)
  {
    const ShadowMapAssignment target = assignShadowMaps(
      maxMaps,
      submitted.size(),
      lit,
      [&submitted](const size_t light) { return submitted[light]->castsShadows(); },
      [&submitted, views](const size_t light) { return shadowImpactOf(*submitted[light], views); },
      m_shadowMapScratch);

    chosen.wantedMaps = maxMaps > 0 ? std::min(maxMaps, m_shadowMapScratch.casters.size()) : 0;
    chosen.shadows = chosen.fade.apply(maxMaps, lit, target, m_shadowMapScratch,
                                       [&submitted](const size_t light) { return submitted[light]->getId(); }, seconds);
  }

  void LightingManager::sampleShadowMapsInCompute()
  {
    m_shadowSampleStages |= vk::PipelineStageFlagBits2::eComputeShader;
  }

  void LightingManager::recordViewUniforms(const CommandBuffer& commandBuffer,
                                           const uint32_t currentFrame,
                                           const glm::vec3 viewPosition) const
  {
    requireActive("LightingManager::recordViewUniforms");

    const CameraUniform cameraUBO = viewPosition;

    m_cameraUniform->recordUpdate(commandBuffer, currentFrame, &cameraUBO);
  }

  const std::vector<std::shared_ptr<Light>>& LightingManager::getDirectionalLightsToRender() const
  {
    return m_directionalLights.lights;
  }

  const std::vector<std::shared_ptr<PointLight>>& LightingManager::getShadowedPointLights() const
  {
    return m_shadowedPointLights;
  }

  const std::vector<std::shared_ptr<SpotLight>>& LightingManager::getShadowedSpotLights() const
  {
    return m_shadowedSpotLights;
  }

  const std::vector<std::shared_ptr<DirectionalLight>>& LightingManager::getShadowedDirectionalLights() const
  {
    return m_shadowedDirectionalLights;
  }

  void LightingManager::renderShadowMaps(const std::shared_ptr<CommandBuffer>& commandBuffer,
                                         const std::shared_ptr<PipelineManager>& pipelineManager,
                                         const ShadowDrawLists& lists,
                                         const vk::DescriptorSet sceneDescriptorSet,
                                         const uint32_t currentFrame) const
  {
    renderPointLightShadowMaps(commandBuffer, pipelineManager, lists.pointLightFaceRuns, lists.volumePointLightFaceRuns,
                               sceneDescriptorSet);

    renderSpotLightShadowMaps(commandBuffer, pipelineManager, lists.spotLightRuns, lists.volumeSpotLightRuns,
                              sceneDescriptorSet, currentFrame);
  }

  void LightingManager::createUniforms()
  {
    m_lightMetadataUniform = std::make_shared<UniformBuffer>(m_logicalDevice, sizeof(LightMetadataUniform));

    m_pointLightsUniform = std::make_shared<UniformBuffer>(m_logicalDevice, sizeof(PointLightUniform) * s_maxLightsPerType);

    m_spotLightsUniform = std::make_shared<UniformBuffer>(m_logicalDevice, sizeof(SpotLightUniform) * s_maxLightsPerType);

    m_directionalLightsUniform = std::make_shared<UniformBuffer>(m_logicalDevice,
                                                                 sizeof(DirectionalLightUniform) * s_maxDirectionalLights);

    m_pointShadowsUniform = std::make_shared<UniformBuffer>(
      m_logicalDevice, sizeof(PointLightShadowUniform) * m_maxShadowMaps.pointLights);

    m_spotShadowsUniform = std::make_shared<UniformBuffer>(
      m_logicalDevice, sizeof(SpotLightShadowUniform) * m_maxShadowMaps.spotLights);

    m_directionalShadowsUniform = std::make_shared<UniformBuffer>(
      m_logicalDevice, sizeof(DirectionalLightShadowUniform) * m_maxShadowMaps.directionalLights);

    m_cameraUniform = std::make_shared<UniformBuffer>(m_logicalDevice, sizeof(CameraUniform));
  }

  void LightingManager::createDescriptorSet()
  {
    const vk::DescriptorSetLayoutBindingFlagsCreateInfo flagsInfo {
      .bindingCount = static_cast<uint32_t>(lightingBindingFlags.size()),
      .pBindingFlags = lightingBindingFlags.data()
    };

    const auto bindings = lightingLayoutBindings(m_maxShadowMaps);

    m_lightingDescriptorSetLayout = m_logicalDevice->createDescriptorSetLayout({
      .pNext = &flagsInfo,
      .bindingCount = static_cast<uint32_t>(bindings.size()),
      .pBindings = bindings.data()
    });

    m_lightingDescriptorSet = std::make_shared<DescriptorSet>(m_logicalDevice, getDescriptorPool(),
                                                              *m_lightingDescriptorSetLayout);
    m_lightingDescriptorSet->updateDescriptorSets([this](const vk::DescriptorSet descriptorSet, const size_t frame)
    {
      std::vector descriptorWrites{{
        m_lightMetadataUniform->getDescriptorSet(0, descriptorSet, frame),
        m_pointLightsUniform->getDescriptorSet(1, descriptorSet, frame),
        m_spotLightsUniform->getDescriptorSet(2, descriptorSet, frame),
        m_cameraUniform->getDescriptorSet(3, descriptorSet, frame),
        m_directionalLightsUniform->getDescriptorSet(6, descriptorSet, frame),
        m_pointShadowsUniform->getDescriptorSet(8, descriptorSet, frame),
        m_spotShadowsUniform->getDescriptorSet(9, descriptorSet, frame),
        m_directionalShadowsUniform->getDescriptorSet(10, descriptorSet, frame)
      }};

      for (const size_t storageBuffer : { 1, 2, 4, 5, 6, 7 })
      {
        descriptorWrites[storageBuffer].descriptorType = vk::DescriptorType::eStorageBuffer;
      }

      return descriptorWrites;
    });
  }

  void LightingManager::updateUniforms(const uint32_t currentFrame)
  {
    updateLightMetadataUniform(currentFrame);

    updatePointLightUniforms(currentFrame);

    updateSpotLightUniforms(currentFrame);

    updateDirectionalLightUniforms(currentFrame);
  }

  void LightingManager::updatePointLightUniforms(const uint32_t currentFrame)
  {
    if (m_pointLights.lights.empty())
    {
      return;
    }

    // Sized to the buffer's fixed capacity: UniformBuffer::update() copies the whole buffer, so
    // the source must cover it. Unused entries stay zeroed and are ignored via the light count.
    m_lightUniformScratch.assign(sizeof(PointLightUniform) * s_maxLightsPerType, std::byte{0});
    auto* lightUniforms = reinterpret_cast<PointLightUniform*>(m_lightUniformScratch.data());
    fillLightUniforms(lightUniforms, m_pointLights.lights, m_pointLights.strengths, m_pointLights.shadows);

    m_pointLightsUniform->update(currentFrame, lightUniforms);

    writeShadowEntries<PointLightShadowUniform>(*m_pointShadowsUniform, currentFrame, m_shadowedPointLights,
                                                m_pointLights.shadows);

    writeShadowMaps(currentFrame, 5, m_pointShadowMapSampler, m_pointShadowMaps, m_shadowedPointLights.size());
  }

  void LightingManager::writeShadowMaps(const uint32_t currentFrame,
                                        const uint32_t binding,
                                        const vk::Sampler sampler,
                                        const ShadowMapPool& pool,
                                        const size_t count) const
  {
    if (count == 0)
    {
      return;
    }

    // A map in use belongs to a lit light
    std::array<vk::DescriptorImageInfo, s_maxLightsPerType> imageInfos;

    for (size_t map = 0; map < count; ++map)
    {
      imageInfos[map] = {
        sampler,
        pool.getMap(map).getImageView(),
        vk::ImageLayout::eDepthStencilReadOnlyOptimal
      };
    }

    const vk::WriteDescriptorSet samplerWrite {
      .dstSet = m_lightingDescriptorSet->getDescriptorSet(currentFrame),
      .dstBinding = binding,
      .dstArrayElement = 0,
      .descriptorCount = static_cast<uint32_t>(count),
      .descriptorType = vk::DescriptorType::eCombinedImageSampler,
      .pImageInfo = imageInfos.data(),
    };

    m_logicalDevice->updateDescriptorSets({ samplerWrite });
  }

  void LightingManager::updateSpotLightUniforms(const uint32_t currentFrame)
  {
    if (m_spotLights.lights.empty())
    {
      return;
    }

    // Sized to the buffer's fixed capacity: UniformBuffer::update() copies the whole buffer, so
    // the source must cover it. Unused entries stay zeroed and are ignored via the light count.
    m_lightUniformScratch.assign(sizeof(SpotLightUniform) * s_maxLightsPerType, std::byte{0});
    auto* lightUniforms = reinterpret_cast<SpotLightUniform*>(m_lightUniformScratch.data());
    fillLightUniforms(lightUniforms, m_spotLights.lights, m_spotLights.strengths, m_spotLights.shadows);

    m_spotLightsUniform->update(currentFrame, lightUniforms);

    writeShadowEntries<SpotLightShadowUniform>(*m_spotShadowsUniform, currentFrame, m_shadowedSpotLights,
                                               m_spotLights.shadows);

    writeShadowMaps(currentFrame, 4, m_shadowMapSampler, m_spotShadowMaps, m_shadowedSpotLights.size());
  }

  void LightingManager::updateDirectionalLightUniforms(const uint32_t currentFrame)
  {
    if (m_directionalLights.lights.empty())
    {
      return;
    }

    // Sized to the buffer's fixed capacity, as for the spot lights
    std::array<DirectionalLightUniform, s_maxDirectionalLights> lightUniforms {};
    fillLightUniforms(lightUniforms.data(), m_directionalLights.lights, m_directionalLights.strengths,
                      m_directionalLights.shadows);

    m_directionalLightsUniform->update(currentFrame, lightUniforms.data());

    writeShadowMaps(currentFrame, 7, m_shadowMapSampler, m_directionalShadowMaps, m_shadowedDirectionalLights.size());
  }

  void LightingManager::recordDirectionalShadows(const CommandBuffer& commandBuffer,
                                                 const uint32_t currentFrame,
                                                 const std::span<const DirectionalCascades> cascades) const
  {
    requireActive("LightingManager::recordDirectionalShadows");

    if (m_shadowedDirectionalLights.empty())
    {
      return;
    }

    // A map in use belongs to a lit light; the command copies the entries before this returns
    std::array<DirectionalLightShadowUniform, s_maxDirectionalLights> entries {};
    const ShadowMapAssignment& shadows = m_directionalLights.shadows;

    for (size_t map = 0; map < m_shadowedDirectionalLights.size(); ++map)
    {
      const DirectionalCascades fitted = map < cascades.size() ? cascades[map] : DirectionalCascades{};

      entries[map] = m_shadowedDirectionalLights[map]->getShadowUniform(fitted, shadows.strengthOf[shadows.lightOf[map]]);
    }

    const vk::DeviceSize used = sizeof(DirectionalLightShadowUniform) * m_shadowedDirectionalLights.size();
    m_directionalShadowsUniform->recordUpdate(commandBuffer, currentFrame, entries.data(), used);
  }

  void LightingManager::createShadowMapSampler()
  {
    constexpr vk::SamplerCreateInfo samplerInfo {
      .magFilter = vk::Filter::eLinear,
      .minFilter = vk::Filter::eLinear,
      .mipmapMode = vk::SamplerMipmapMode::eNearest,
      .addressModeU = vk::SamplerAddressMode::eClampToBorder,
      .addressModeV = vk::SamplerAddressMode::eClampToBorder,
      .addressModeW = vk::SamplerAddressMode::eClampToBorder,
      .mipLodBias = 0.0f,
      .anisotropyEnable = vk::False,
      .compareEnable = vk::True,
      .compareOp = vk::CompareOp::eLessOrEqual,
      .minLod = 0.0f,
      .maxLod = 0.0f,
      .borderColor = vk::BorderColor::eFloatOpaqueWhite,
      .unnormalizedCoordinates = vk::False,
    };

    m_shadowMapSampler = m_logicalDevice->createSampler(samplerInfo);

    vk::SamplerCreateInfo pointSamplerInfo = samplerInfo;
    pointSamplerInfo.compareOp = vk::CompareOp::eGreaterOrEqual;

    m_pointShadowMapSampler = m_logicalDevice->createSampler(pointSamplerInfo);
  }

  void LightingManager::renderPointLightShadowMaps(const std::shared_ptr<CommandBuffer>& commandBuffer,
                                                   const std::shared_ptr<PipelineManager>& pipelineManager,
                                                   const std::span<const std::vector<DrawRun>> faceRuns,
                                                   const std::span<const std::vector<DrawRun>> volumeFaceRuns,
                                                   const vk::DescriptorSet sceneDescriptorSet) const
  {
    for (size_t map = 0; map < m_shadowedPointLights.size(); ++map)
    {
      const std::shared_ptr<PointLight>& light = m_shadowedPointLights[map];

      const GpuProfileScope lightScope(*commandBuffer, "Point light shadow map");

      // Renderer3D builds six lists per light, in this order and in face order
      const size_t firstList = map * 6;

      const auto shadowExtent = light->getShadowMapExtent();
      const auto viewProjections = light->getLightViewProjectionMatrices();
      const ImageResource& shadowMap = m_pointShadowMaps.getMap(map);

      transitionShadowMapForRendering(commandBuffer, shadowMap);

      for (uint32_t face = 0; face < 6; ++face)
      {
        const size_t list = firstList + face;
        const std::span<const DrawRun> runs = list < faceRuns.size()
                                              ? std::span<const DrawRun>(faceRuns[list])
                                              : std::span<const DrawRun>();
        const std::span<const DrawRun> volumeRuns = list < volumeFaceRuns.size()
                                                    ? std::span<const DrawRun>(volumeFaceRuns[list])
                                                    : std::span<const DrawRun>();

        // Every face is begun, so that an empty one is still cleared
        beginShadowRendering(commandBuffer, shadowMap.getFaceImageView(face), shadowExtent, 0.0f);

        if (!runs.empty())
        {
          constexpr auto pipeline = PipelineType::pointLightShadowMap;

          pipelineManager->bindGraphicsPipeline(commandBuffer, pipeline);

          pipelineManager->pushGraphicsPipelineConstants<glm::mat4>(commandBuffer, pipeline,
                                                                    vk::ShaderStageFlagBits::eVertex, 0,
                                                                    viewProjections[face]);

          pipelineManager->bindGraphicsPipelineDescriptorSet(commandBuffer, pipeline, sceneDescriptorSet, 0);

          drawShadowCasters(commandBuffer, runs);
        }

        if (!volumeRuns.empty())
        {
          constexpr auto volumePipeline = PipelineType::volumeSurfacePointLightShadowMap;

          pipelineManager->bindGraphicsPipeline(commandBuffer, volumePipeline);

          pipelineManager->pushGraphicsPipelineConstants<glm::mat4>(commandBuffer, volumePipeline,
                                                                    vk::ShaderStageFlagBits::eVertex, 0,
                                                                    viewProjections[face]);

          // Rebound, since the pipeline layouts differ
          pipelineManager->bindGraphicsPipelineDescriptorSet(commandBuffer, volumePipeline, sceneDescriptorSet, 0);

          drawVolumeShadowCasters(commandBuffer, volumeRuns);
        }

        commandBuffer->endRendering();
      }

      transitionShadowMapForSampling(commandBuffer, shadowMap);
    }
  }

  void LightingManager::renderSpotLightShadowMaps(const std::shared_ptr<CommandBuffer>& commandBuffer,
                                                  const std::shared_ptr<PipelineManager>& pipelineManager,
                                                  const std::span<const std::vector<DrawRun>> spotLightRuns,
                                                  const std::span<const std::vector<DrawRun>> volumeSpotLightRuns,
                                                  const vk::DescriptorSet sceneDescriptorSet,
                                                  const uint32_t currentFrame) const
  {
    for (size_t map = 0; map < m_shadowedSpotLights.size(); ++map)
    {
      const std::shared_ptr<SpotLight>& light = m_shadowedSpotLights[map];

      // Renderer3D builds one list per light, in this order
      const std::span<const DrawRun> runs = map < spotLightRuns.size()
                                            ? std::span<const DrawRun>(spotLightRuns[map])
                                            : std::span<const DrawRun>();
      const std::span<const DrawRun> volumeRuns = map < volumeSpotLightRuns.size()
                                                  ? std::span<const DrawRun>(volumeSpotLightRuns[map])
                                                  : std::span<const DrawRun>();

      const GpuProfileScope lightScope(*commandBuffer, "Spot light shadow map");

      const auto shadowExtent = light->getShadowMapExtent();
      const ImageResource& shadowMap = m_spotShadowMaps.getMap(map);

      transitionShadowMapForRendering(commandBuffer, shadowMap);

      beginShadowRendering(commandBuffer, shadowMap.getImageView(), shadowExtent, 1.0f);

      RenderInfo shadowRenderInfo = {
        .commandBuffer = commandBuffer,
        .currentFrame = currentFrame,
        .viewPosition = light->getPosition(),
        .viewMatrix = light->getLightViewProjectionMatrix(),
        .extent = shadowExtent
      };

      pipelineManager->bindGraphicsPipeline(shadowRenderInfo.commandBuffer, PipelineType::shadow);

      pipelineManager->pushGraphicsPipelineConstants<glm::mat4>(
        shadowRenderInfo.commandBuffer,
        PipelineType::shadow,
        vk::ShaderStageFlagBits::eVertex,
        0,
        shadowRenderInfo.viewMatrix
      );

      pipelineManager->bindGraphicsPipelineDescriptorSet(
        shadowRenderInfo.commandBuffer,
        PipelineType::shadow,
        sceneDescriptorSet,
        0
      );

      drawShadowCasters(shadowRenderInfo.commandBuffer, runs);

      if (!volumeRuns.empty())
      {
        constexpr auto volumePipeline = PipelineType::volumeSurfaceShadow;

        pipelineManager->bindGraphicsPipeline(shadowRenderInfo.commandBuffer, volumePipeline);

        pipelineManager->pushGraphicsPipelineConstants<glm::mat4>(
          shadowRenderInfo.commandBuffer,
          volumePipeline,
          vk::ShaderStageFlagBits::eVertex,
          0,
          shadowRenderInfo.viewMatrix
        );

        // Rebound, since the pipeline layouts differ
        pipelineManager->bindGraphicsPipelineDescriptorSet(shadowRenderInfo.commandBuffer, volumePipeline, sceneDescriptorSet, 0);

        drawVolumeShadowCasters(shadowRenderInfo.commandBuffer, volumeRuns);
      }

      commandBuffer->endRendering();

      transitionShadowMapForSampling(commandBuffer, shadowMap);
    }
  }

  void LightingManager::renderDirectionalShadowMaps(const std::shared_ptr<CommandBuffer>& commandBuffer,
                                                    const std::shared_ptr<PipelineManager>& pipelineManager,
                                                    const std::span<const std::vector<DrawRun>> directionalLightRuns,
                                                    const std::span<const std::vector<DrawRun>> volumeDirectionalLightRuns,
                                                    const std::span<const DirectionalCascades> cascades,
                                                    const vk::DescriptorSet sceneDescriptorSet) const
  {
    for (size_t map = 0; map < m_shadowedDirectionalLights.size(); ++map)
    {
      // Renderer3D builds s_maxShadowCascades lists per light, in this order and in cascade order
      const size_t firstList = map * s_maxShadowCascades;
      const uint32_t fittedCount = map < cascades.size() ? cascades[map].count : 0;
      const ImageResource& shadowMap = m_directionalShadowMaps.getMap(map);

      transitionShadowMapForRendering(commandBuffer, shadowMap);

      for (uint32_t cascade = 0; cascade < fittedCount; ++cascade)
      {
        const size_t list = firstList + cascade;
        const std::span<const DrawRun> runs = list < directionalLightRuns.size()
                                              ? std::span<const DrawRun>(directionalLightRuns[list])
                                              : std::span<const DrawRun>();
        const std::span<const DrawRun> volumeRuns = list < volumeDirectionalLightRuns.size()
                                                    ? std::span<const DrawRun>(volumeDirectionalLightRuns[list])
                                                    : std::span<const DrawRun>();

        const glm::mat4& viewProjection = cascades[map].cascades[cascade].viewProjection;

        // Every fitted cascade is begun, so that an empty one is still cleared
        beginShadowRendering(commandBuffer, shadowMap.getLayerImageView(cascade),
                             m_shadowedDirectionalLights[map]->getShadowMapExtent(), 1.0f);

        if (!runs.empty())
        {
          constexpr auto pipeline = PipelineType::shadow;

          pipelineManager->bindGraphicsPipeline(commandBuffer, pipeline);

          pipelineManager->pushGraphicsPipelineConstants<glm::mat4>(commandBuffer, pipeline,
                                                                    vk::ShaderStageFlagBits::eVertex, 0, viewProjection);

          pipelineManager->bindGraphicsPipelineDescriptorSet(commandBuffer, pipeline, sceneDescriptorSet, 0);

          drawShadowCasters(commandBuffer, runs);
        }

        if (!volumeRuns.empty())
        {
          constexpr auto volumePipeline = PipelineType::volumeSurfaceShadow;

          pipelineManager->bindGraphicsPipeline(commandBuffer, volumePipeline);

          pipelineManager->pushGraphicsPipelineConstants<glm::mat4>(commandBuffer, volumePipeline,
                                                                    vk::ShaderStageFlagBits::eVertex, 0, viewProjection);

          // Rebound, since the pipeline layouts differ
          pipelineManager->bindGraphicsPipelineDescriptorSet(commandBuffer, volumePipeline, sceneDescriptorSet, 0);

          drawVolumeShadowCasters(commandBuffer, volumeRuns);
        }

        commandBuffer->endRendering();
      }

      transitionShadowMapForSampling(commandBuffer, shadowMap);
    }
  }

  void LightingManager::createDescriptorPool()
  {
    const std::array<vk::DescriptorPoolSize, 3> poolSizes {{
      {vk::DescriptorType::eUniformBuffer, m_logicalDevice->getMaxFramesInFlight() * m_descriptorPoolSize},
      {vk::DescriptorType::eCombinedImageSampler,
       m_logicalDevice->getMaxFramesInFlight() *
         (m_maxShadowMaps.pointLights + m_maxShadowMaps.spotLights + m_maxShadowMaps.directionalLights)},
      {vk::DescriptorType::eStorageBuffer, m_logicalDevice->getMaxFramesInFlight() * 20}
    }};

    const vk::DescriptorPoolCreateInfo poolCreateInfo {
      .maxSets = m_logicalDevice->getMaxFramesInFlight() * m_descriptorPoolSize,
      .poolSizeCount = static_cast<uint32_t>(poolSizes.size()),
      .pPoolSizes = poolSizes.data()
    };

    m_descriptorPools.push_back(m_logicalDevice->createDescriptorPool(poolCreateInfo));
  }

  vk::DescriptorPool LightingManager::getDescriptorPool()
  {
    m_currentDescriptorPoolSize++;

    if (m_currentDescriptorPoolSize > m_descriptorPoolSize)
    {
      m_currentDescriptorPoolSize = 1;
      createDescriptorPool();
    }

    return m_descriptorPools.back();
  }

  void LightingManager::updateLightMetadataUniform(const uint32_t currentFrame)
  {
    const size_t numPointLights = m_pointLights.lights.size();
    const size_t numSpotLights = m_spotLights.lights.size();
    const size_t numDirectionalLights = m_directionalLights.lights.size();

    // Written every frame for the current frame only, as the light positions in it move
    LightMetadataUniform lightMetadataUBO {
      .numPointLights = static_cast<int>(numPointLights),
      .numSpotLights = static_cast<int>(numSpotLights),
      .numDirectionalLights = static_cast<int>(numDirectionalLights),
      .padding = 0,
      .pointLightCull = {},
      .spotLightCull = {}
    };

    // Entries past the counts stay zero, whose squared range of 0 no point reaches, so the shader needs no count test
    for (size_t i = 0; i < numPointLights; ++i)
    {
      lightMetadataUBO.pointLightCull[i] = makeLightCull(*m_pointLights.lights[i]);
    }

    for (size_t i = 0; i < numSpotLights; ++i)
    {
      lightMetadataUBO.spotLightCull[i] = makeLightCull(*m_spotLights.lights[i]);
    }

    m_lightMetadataUniform->update(currentFrame, &lightMetadataUBO);
  }

  void LightingManager::transitionShadowMapForRendering(const std::shared_ptr<CommandBuffer>& commandBuffer,
                                                        const ImageResource& shadowMap) const
  {
    // The shadow map was last sampled as DEPTH_STENCIL_READ_ONLY_OPTIMAL (or is in its initial
    // layout). Every layer is cleared on load, so discard the old contents.
    const vk::ImageMemoryBarrier2 shadowMapBarrier {
      .srcStageMask = m_shadowSampleStages,
      .srcAccessMask = vk::AccessFlagBits2::eNone,
      .dstStageMask = vk::PipelineStageFlagBits2::eEarlyFragmentTests |
                      vk::PipelineStageFlagBits2::eLateFragmentTests,
      .dstAccessMask = vk::AccessFlagBits2::eDepthStencilAttachmentRead |
                       vk::AccessFlagBits2::eDepthStencilAttachmentWrite,
      .oldLayout = vk::ImageLayout::eUndefined,
      .newLayout = vk::ImageLayout::eDepthStencilAttachmentOptimal,
      .srcQueueFamilyIndex = vk::QueueFamilyIgnored,
      .dstQueueFamilyIndex = vk::QueueFamilyIgnored,
      .image = shadowMap.getImage(),
      .subresourceRange = {
        .aspectMask = vk::ImageAspectFlagBits::eDepth,
        .baseMipLevel = 0,
        .levelCount = 1,
        .baseArrayLayer = 0,
        .layerCount = vk::RemainingArrayLayers
      }
    };

    const vk::DependencyInfo dependencyInfo {
      .imageMemoryBarrierCount = 1,
      .pImageMemoryBarriers = &shadowMapBarrier
    };

    commandBuffer->pipelineBarrier(dependencyInfo);
  }

  void LightingManager::beginShadowRendering(const std::shared_ptr<CommandBuffer>& commandBuffer,
                                             const vk::ImageView depthView,
                                             const vk::Extent2D extent,
                                             const float clearDepth)
  {
    const vk::RenderingAttachmentInfo depthRenderingAttachmentInfo {
      .imageView = depthView,
      .imageLayout = vk::ImageLayout::eDepthStencilAttachmentOptimal,
      .loadOp = vk::AttachmentLoadOp::eClear,
      .storeOp = vk::AttachmentStoreOp::eStore,
      .clearValue = vk::ClearDepthStencilValue{ .depth = clearDepth, .stencil = 0 }
    };

    const vk::RenderingInfo renderingInfo {
      .renderArea = {
        .offset = {0, 0},
        .extent = extent,
      },
      .layerCount = 1,
      .colorAttachmentCount = 0,
      .pColorAttachments = nullptr,
      .pDepthAttachment = &depthRenderingAttachmentInfo,
    };

    commandBuffer->beginRendering(renderingInfo);

    const vk::Viewport viewport {
      .x = 0.0f,
      .y = 0.0f,
      .width = static_cast<float>(extent.width),
      .height = static_cast<float>(extent.height),
      .minDepth = 0.0f,
      .maxDepth = 1.0f
    };
    commandBuffer->setViewport(viewport);

    commandBuffer->setScissor(vk::Rect2D{{0, 0}, extent});
  }

  void LightingManager::transitionShadowMapForSampling(const std::shared_ptr<CommandBuffer>& commandBuffer,
                                                       const ImageResource& shadowMap) const
  {
    // Hand the shadow map over to the lighting shaders, which sample it with a descriptor
    // declaring DEPTH_STENCIL_READ_ONLY_OPTIMAL.
    const vk::ImageMemoryBarrier2 shadowMapBarrier {
      .srcStageMask = vk::PipelineStageFlagBits2::eEarlyFragmentTests |
                      vk::PipelineStageFlagBits2::eLateFragmentTests,
      .srcAccessMask = vk::AccessFlagBits2::eDepthStencilAttachmentWrite,
      .dstStageMask = m_shadowSampleStages,
      .dstAccessMask = vk::AccessFlagBits2::eShaderSampledRead,
      .oldLayout = vk::ImageLayout::eDepthStencilAttachmentOptimal,
      .newLayout = vk::ImageLayout::eDepthStencilReadOnlyOptimal,
      .srcQueueFamilyIndex = vk::QueueFamilyIgnored,
      .dstQueueFamilyIndex = vk::QueueFamilyIgnored,
      .image = shadowMap.getImage(),
      .subresourceRange = {
        .aspectMask = vk::ImageAspectFlagBits::eDepth,
        .baseMipLevel = 0,
        .levelCount = 1,
        .baseArrayLayer = 0,
        .layerCount = vk::RemainingArrayLayers
      }
    };

    const vk::DependencyInfo dependencyInfo {
      .imageMemoryBarrierCount = 1,
      .pImageMemoryBarriers = &shadowMapBarrier
    };

    commandBuffer->pipelineBarrier(dependencyInfo);
  }
} // namespace vke