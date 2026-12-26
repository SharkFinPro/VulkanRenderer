#include "LightingManager.h"
#include "LightTileBuffers.h"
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
#include <array>
#include <iostream>
#include <limits>
#include <span>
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

  static_assert(sizeof(vke::LightMetadataUniform) <= 65536);

  // The fewest entries a light buffer is made for, and the fewest nodes the light hierarchy's is
  constexpr size_t minimumLightCapacity = 8;
  constexpr size_t minimumHierarchyCapacity = 32;

  // The lit fragment shaders, and the fog's compute pass
  constexpr vk::ShaderStageFlags shadedStages = vk::ShaderStageFlagBits::eFragment | vk::ShaderStageFlagBits::eCompute;
  // Also read by the smoke's vertex shader, which lights its particles
  constexpr vk::ShaderStageFlags particleStages = shadedStages | vk::ShaderStageFlagBits::eVertex;

  constexpr vk::DescriptorSetLayoutBinding lightMetadataLayout {
    .binding = 0,
    .descriptorType = vk::DescriptorType::eUniformBuffer,
    .descriptorCount = 1,
    .stageFlags = particleStages | vk::ShaderStageFlagBits::eClosestHitKHR
  };

  constexpr vk::DescriptorSetLayoutBinding pointLightsLayout {
    .binding = 1,
    .descriptorType = vk::DescriptorType::eStorageBuffer,
    .descriptorCount = 1,
    .stageFlags = particleStages | vk::ShaderStageFlagBits::eClosestHitKHR
  };

  constexpr vk::DescriptorSetLayoutBinding spotLightsLayout {
    .binding = 2,
    .descriptorType = vk::DescriptorType::eStorageBuffer,
    .descriptorCount = 1,
    .stageFlags = particleStages | vk::ShaderStageFlagBits::eClosestHitKHR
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
    .stageFlags = particleStages | vk::ShaderStageFlagBits::eClosestHitKHR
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

  // The frame's light tile data (LightTileBuffers), which the lit shaders and the fog walk their lights by
  constexpr vk::DescriptorSetLayoutBinding lightTilesLayout {
    .binding = 11,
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
  constexpr std::array<vk::DescriptorSetLayoutBinding, 12> lightingLayoutBindings(const vke::ShadowMapLimits& maps)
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
      directionalShadowsLayout,
      lightTilesLayout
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

  // A light reaches a point when its squared distance is below the squared range, so a light without a range (0)
  // carries the largest float, and an entry of zeros reaches nowhere
  glm::vec4 makeLightCull(const vke::Light& light)
  {
    const float range = light.getRange();

    return glm::vec4(light.getPosition(), vke::cullRangeSquared(range));
  }

  void writeCulls(const std::span<glm::vec4> culls,
                  const std::vector<std::shared_ptr<vke::Light>>& lights)
  {
    for (size_t i = 0; i < std::min(lights.size(), culls.size()); ++i)
    {
      culls[i] = makeLightCull(*lights[i]);
    }
  }

  vk::WriteDescriptorSet storageWrite(const vk::DescriptorSet set,
                                      const uint32_t binding,
                                      const vke::MappedStorageBuffer& buffer)
  {
    return {
      .dstSet = set,
      .dstBinding = binding,
      .dstArrayElement = 0,
      .descriptorCount = 1,
      .descriptorType = vk::DescriptorType::eStorageBuffer,
      .pBufferInfo = &buffer.getBufferInfo()
    };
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

  // Writes the chosen lights' entries, with their shadow maps, straight into the mapped buffer
  template <typename Uniform>
  void writeLights(Uniform* entries,
                   const std::vector<std::shared_ptr<vke::Light>>& lights,
                   const std::vector<float>& strengths,
                   const vke::ShadowMapAssignment& shadows)
  {
    for (size_t i = 0; i < lights.size(); ++i)
    {
      // Built aside, since the mapping is for writing and reading it back is slow
      Uniform uniform = std::get<Uniform>(lights[i]->getUniform());
      dim(uniform, strengths[i]);

      if (const int32_t map = shadows.mapOf[i]; map >= 0)
      {
        uniform.shadowMapIndex = map;
      }

      entries[i] = uniform;
    }
  }

  // Writes entry m of a shadow array for the light of map m; only the lights with a map need one
  template <typename Uniform, typename ShadowedLight>
  void writeShadowEntries(const vke::UniformBuffer& buffer,
                          const uint32_t currentFrame,
                          const std::vector<std::shared_ptr<ShadowedLight>>& shadowed,
                          const vke::ShadowMapAssignment& shadows,
                          std::vector<Uniform>& entries)
  {
    if (shadowed.empty())
    {
      return;
    }

    // A map in use belongs to a lit light
    entries.resize(shadowed.size());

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
      m_pointLights{ .slots = s_maxLightsPerType },
      m_spotLights{ .slots = s_maxLightsPerType },
      m_directionalLights{ .slots = s_maxDirectionalLights },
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

    m_lightTileBuffers = std::make_shared<LightTileBuffers>(m_logicalDevice, getDescriptorPool());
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

    m_lightTileBuffers.reset();

    // The set before the pools it was allocated from, which also free its sets
    shutDown(m_lightingDescriptorSet);
    m_lightingDescriptorSetLayout.clear();
    shutDown(m_lightMetadataUniform);
    shutDown(m_pointShadowsUniform);
    shutDown(m_spotShadowsUniform);
    shutDown(m_directionalShadowsUniform);
    shutDown(m_cameraUniform);
    m_lightBuffers.clear();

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
      chosen->shadows.reset(0);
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

    chooseShadowedType(m_pointLightsToRender, views, limits.pointLights, seconds, m_pointLights,
                       m_shadowedPointLights, m_pointShadowMaps);
    chooseShadowedType(m_spotLightsToRender, views, limits.spotLights, seconds, m_spotLights, m_shadowedSpotLights,
                       m_spotShadowMaps);
    chooseShadowedType(m_directionalLightsToRender, views, limits.directionalLights, seconds, m_directionalLights,
                       m_shadowedDirectionalLights, m_directionalShadowMaps);

    updateUniforms(currentFrame);
  }

  void LightingManager::prepareLightTiles(const uint32_t currentFrame,
                                          const std::span<const LightTileCamera> cameras)
  {
    requireActive("LightingManager::prepareLightTiles");

    if (!cameras.empty())
    {
      gatherLightSpheres();
    }

    m_lightTileBuffers->prepare(currentFrame, cameras, m_pointSpheres, m_spotSpheres);

    if (!cameras.empty())
    {
      writeLightTileDescriptor(currentFrame);
    }
  }

  void LightingManager::gatherLightSpheres()
  {
    const auto gather = [](const std::vector<std::shared_ptr<Light>>& lights, std::vector<LightSphere>& spheres) {
      spheres.clear();

      for (const std::shared_ptr<Light>& light : lights)
      {
        spheres.push_back({ light->getPosition(), light->getRange() });
      }
    };

    gather(m_pointLights.lights, m_pointSpheres);
    gather(m_spotLights.lights, m_spotSpheres);
  }

  void LightingManager::prepareLightHierarchy(const uint32_t currentFrame)
  {
    requireActive("LightingManager::prepareLightHierarchy");

    // Hits test the cull entries while every light has one. Buffer device addresses are enabled for ray tracing alone.
    const bool culled = m_pointLights.lights.size() <= s_lightCulls && m_spotLights.lights.size() <= s_lightCulls;

    if (culled || !m_logicalDevice->getPhysicalDevice()->supportsRayTracing())
    {
      return;
    }

    gatherLightSpheres();
    m_lightHierarchy.build(m_pointSpheres, m_spotSpheres);

    const size_t slots = m_lightHierarchy.getSlotCount();

    if (slots == 0)
    {
      return;
    }

    // Its address is read every frame, so a replaced buffer needs nothing rewritten
    MappedStorageBuffer& buffer = m_lightBuffers[currentFrame].lightHierarchy;
    static_cast<void>(buffer.reserve(m_logicalDevice, slots, sizeof(LightNode), minimumHierarchyCapacity,
                                     vk::BufferUsageFlagBits::eShaderDeviceAddress));
    m_lightHierarchy.write(buffer.data<LightNode>());

    LightMetadataUniform metadata = lightCounts();
    metadata.lightHierarchyAddress = m_logicalDevice->getBufferDeviceAddress(buffer.getBufferInfo().buffer);
    metadata.pointLightNodes = m_lightHierarchy.getPointNodeCount();
    metadata.spotLightNodes = m_lightHierarchy.getSpotNodeCount();
    metadata.rangelessPointLights = m_lightHierarchy.getPointRangelessCount();
    metadata.rangelessSpotLights = m_lightHierarchy.getSpotRangelessCount();

    // Up to the cull entries, which keep what update() wrote
    m_lightMetadataUniform->update(currentFrame, &metadata, offsetof(LightMetadataUniform, pointLightCull));
  }

  void LightingManager::writeLightTileDescriptor(const uint32_t currentFrame) const
  {
    // Every time, since the buffer is replaced as it grows and made again after it was given up
    const vk::DescriptorBufferInfo bufferInfo {
      .buffer = m_lightTileBuffers->getFrame(currentFrame).buffer,
      .offset = 0,
      .range = vk::WholeSize
    };

    m_lightingDescriptorSet->updateDescriptorSet(currentFrame,
      [&bufferInfo](const vk::DescriptorSet descriptorSet, const size_t)
      {
        return std::array { vk::WriteDescriptorSet {
          .dstSet = descriptorSet,
          .dstBinding = lightTilesLayout.binding,
          .descriptorCount = 1,
          .descriptorType = lightTilesLayout.descriptorType,
          .pBufferInfo = &bufferInfo
        } };
      });
  }

  const LightTileBuffers& LightingManager::getLightTileBuffers() const
  {
    requireActive("LightingManager::getLightTileBuffers");

    return *m_lightTileBuffers;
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

  void LightingManager::chooseType(const std::vector<std::shared_ptr<Light>>& submitted,
                                   ChosenLights& chosen,
                                   const char* type)
  {
    if (submitted.size() > chosen.slots && !chosen.reportedLimit)
    {
      chosen.reportedLimit = true;
      std::cerr << "More than " << chosen.slots << ' ' << type
                << " lights in a frame; the brightest at the camera are used" << std::endl;
    }

    // Only the size is read unless there are more lights than slots
    m_scores.resize(submitted.size());
    chooseLights(m_scores, m_choiceScratch, chosen.slots, chosen.choice);

    chosen.lights.clear();

    for (const uint32_t light : chosen.choice.lights)
    {
      chosen.lights.push_back(submitted[light]);
    }
  }

  template <typename ShadowedLight>
  void LightingManager::chooseShadowedType(const std::vector<std::shared_ptr<Light>>& submitted,
                                           const std::span<const CameraView> views,
                                           const size_t maxMaps,
                                           const float seconds,
                                           ChosenLights& chosen,
                                           std::vector<std::shared_ptr<ShadowedLight>>& shadowed,
                                           ShadowMapPool& pool)
  {
    if (submitted.size() > chosen.slots)
    {
      scoreLights(submitted, views);
    }

    chooseType(submitted, chosen, pool.getType());
    const std::span<const uint32_t> lit = chosen.choice.lights;

    pool.startFrame();
    assignMaps(submitted, views, lit, std::min(maxMaps, pool.getMost()), seconds, chosen);
    pool.lend(m_logicalDevice, chosen.shadows.count(), chosen.wantedMaps);

    // There was no memory for all of them: the maps there are go to the lights of most impact
    if (chosen.shadows.count() > pool.getMost())
    {
      chosen.fade.reset();
      assignMaps(submitted, views, lit, pool.getMost(), seconds, chosen);
    }

    shadowed.clear();

    for (uint32_t map = 0; map < chosen.shadows.count(); ++map)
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
    assignShadowMaps(
      maxMaps,
      submitted.size(),
      lit,
      [&submitted](const size_t light) { return submitted[light]->castsShadows(); },
      [&submitted, views](const size_t light) { return shadowImpactOf(*submitted[light], views); },
      m_shadowMapScratch,
      chosen.target);

    chosen.wantedMaps = maxMaps > 0 ? std::min(maxMaps, m_shadowMapScratch.casters.size()) : 0;
    chosen.fade.apply(maxMaps, lit, chosen.target, m_shadowMapScratch,
                      [&submitted](const size_t light) { return submitted[light]->getId(); }, seconds, chosen.shadows);
  }

  void LightingManager::sampleShadowMapsInCompute()
  {
    m_shadowSampleStages |= vk::PipelineStageFlagBits2::eComputeShader;
  }

  void LightingManager::recordViewUniforms(const CommandBuffer& commandBuffer,
                                           const uint32_t currentFrame,
                                           const glm::vec3 viewPosition,
                                           const uint32_t lightTileBase) const
  {
    requireActive("LightingManager::recordViewUniforms");

    const CameraUniform cameraUBO { viewPosition, lightTileBase };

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

    m_pointShadowsUniform = std::make_shared<UniformBuffer>(
      m_logicalDevice, sizeof(PointLightShadowUniform) * m_maxShadowMaps.pointLights);

    m_spotShadowsUniform = std::make_shared<UniformBuffer>(
      m_logicalDevice, sizeof(SpotLightShadowUniform) * m_maxShadowMaps.spotLights);

    m_directionalShadowsUniform = std::make_shared<UniformBuffer>(
      m_logicalDevice, sizeof(DirectionalLightShadowUniform) * m_maxShadowMaps.directionalLights);

    m_cameraUniform = std::make_shared<UniformBuffer>(m_logicalDevice, sizeof(CameraUniform));

    // With no lights yet, the smallest buffers, so that the sets have something to name
    m_lightBuffers.resize(m_logicalDevice->getMaxFramesInFlight());

    for (uint32_t frame = 0; frame < m_logicalDevice->getMaxFramesInFlight(); ++frame)
    {
      static_cast<void>(reserveLightBuffers(frame));
    }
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
        m_cameraUniform->getDescriptorSet(3, descriptorSet, frame),
        m_pointShadowsUniform->getDescriptorSet(8, descriptorSet, frame),
        m_spotShadowsUniform->getDescriptorSet(9, descriptorSet, frame),
        m_directionalShadowsUniform->getDescriptorSet(10, descriptorSet, frame)
      }};

      for (const size_t storageBuffer : { 2, 3, 4 })
      {
        descriptorWrites[storageBuffer].descriptorType = vk::DescriptorType::eStorageBuffer;
      }

      return descriptorWrites;
    });

    for (uint32_t frame = 0; frame < m_logicalDevice->getMaxFramesInFlight(); ++frame)
    {
      writeLightBufferDescriptors(frame);
    }
  }

  bool LightingManager::reserveLightBuffers(const uint32_t currentFrame)
  {
    const auto reserve = [this](MappedStorageBuffer& buffer, const size_t count, const size_t elementSize) {
      return buffer.reserve(m_logicalDevice, std::max<size_t>(count, 1), elementSize, minimumLightCapacity);
    };

    LightBuffers& buffers = m_lightBuffers[currentFrame];

    const bool points = reserve(buffers.pointLights, m_pointLights.lights.size(), sizeof(PointLightUniform));
    const bool spots = reserve(buffers.spotLights, m_spotLights.lights.size(), sizeof(SpotLightUniform));
    const bool directionals = reserve(buffers.directionalLights, m_directionalLights.lights.size(),
                                      sizeof(DirectionalLightUniform));

    return points || spots || directionals;
  }

  void LightingManager::writeLightBufferDescriptors(const uint32_t currentFrame) const
  {
    m_lightingDescriptorSet->updateDescriptorSet(currentFrame,
      [this](const vk::DescriptorSet descriptorSet, const size_t frame)
      {
        const LightBuffers& buffers = m_lightBuffers[frame];

        return std::array {
          storageWrite(descriptorSet, pointLightsLayout.binding, buffers.pointLights),
          storageWrite(descriptorSet, spotLightsLayout.binding, buffers.spotLights),
          storageWrite(descriptorSet, directionalLightsLayout.binding, buffers.directionalLights)
        };
      });
  }

  void LightingManager::updateUniforms(const uint32_t currentFrame)
  {
    // Only this frame's buffers and set, which the GPU is done with, and before anything of the frame binds the set
    if (reserveLightBuffers(currentFrame))
    {
      writeLightBufferDescriptors(currentFrame);
    }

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

    writeLights(m_lightBuffers[currentFrame].pointLights.data<PointLightUniform>(), m_pointLights.lights,
                m_pointLights.choice.strengths, m_pointLights.shadows);

    writeShadowEntries(*m_pointShadowsUniform, currentFrame, m_shadowedPointLights, m_pointLights.shadows,
                       m_pointShadowEntries);

    writeShadowMaps(currentFrame, 5, m_pointShadowMapSampler, m_pointShadowMaps, m_shadowedPointLights.size());
  }

  void LightingManager::writeShadowMaps(const uint32_t currentFrame,
                                        const uint32_t binding,
                                        const vk::Sampler sampler,
                                        const ShadowMapPool& pool,
                                        const size_t count)
  {
    if (count == 0)
    {
      return;
    }

    // A map in use belongs to a lit light
    m_shadowImageInfos.resize(count);

    for (size_t map = 0; map < count; ++map)
    {
      m_shadowImageInfos[map] = {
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
      .pImageInfo = m_shadowImageInfos.data(),
    };

    m_logicalDevice->updateDescriptorSets({ samplerWrite });
  }

  void LightingManager::updateSpotLightUniforms(const uint32_t currentFrame)
  {
    if (m_spotLights.lights.empty())
    {
      return;
    }

    writeLights(m_lightBuffers[currentFrame].spotLights.data<SpotLightUniform>(), m_spotLights.lights,
                m_spotLights.choice.strengths, m_spotLights.shadows);

    writeShadowEntries(*m_spotShadowsUniform, currentFrame, m_shadowedSpotLights, m_spotLights.shadows,
                       m_spotShadowEntries);

    writeShadowMaps(currentFrame, 4, m_shadowMapSampler, m_spotShadowMaps, m_shadowedSpotLights.size());
  }

  void LightingManager::updateDirectionalLightUniforms(const uint32_t currentFrame)
  {
    if (m_directionalLights.lights.empty())
    {
      return;
    }

    writeLights(m_lightBuffers[currentFrame].directionalLights.data<DirectionalLightUniform>(),
                m_directionalLights.lights, m_directionalLights.choice.strengths, m_directionalLights.shadows);

    writeShadowMaps(currentFrame, 7, m_shadowMapSampler, m_directionalShadowMaps, m_shadowedDirectionalLights.size());
  }

  void LightingManager::recordDirectionalShadows(const CommandBuffer& commandBuffer,
                                                 const uint32_t currentFrame,
                                                 const std::span<const DirectionalCascades> cascades)
  {
    requireActive("LightingManager::recordDirectionalShadows");

    if (m_shadowedDirectionalLights.empty())
    {
      return;
    }

    // A map in use belongs to a lit light; the command copies the entries before this returns
    std::vector<DirectionalLightShadowUniform>& entries = m_directionalShadowEntries;
    entries.resize(m_shadowedDirectionalLights.size());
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

  LightMetadataUniform LightingManager::lightCounts() const
  {
    LightMetadataUniform metadata {};
    metadata.numPointLights = static_cast<int32_t>(m_pointLights.lights.size());
    metadata.numSpotLights = static_cast<int32_t>(m_spotLights.lights.size());
    metadata.numDirectionalLights = static_cast<int32_t>(m_directionalLights.lights.size());

    return metadata;
  }

  void LightingManager::updateLightMetadataUniform(const uint32_t currentFrame)
  {
    LightMetadataUniform metadata = lightCounts();

    writeCulls(metadata.pointLightCull, m_pointLights.lights);
    writeCulls(metadata.spotLightCull, m_spotLights.lights);

    m_lightMetadataUniform->update(currentFrame, &metadata);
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