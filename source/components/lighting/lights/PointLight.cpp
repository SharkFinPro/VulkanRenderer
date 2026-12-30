#include "PointLight.h"
#include "components/logicalDevice/LogicalDevice.h"

#include <glm/ext/matrix_clip_space.hpp>
#include <glm/ext/matrix_transform.hpp>

namespace vke {

  PointLight::PointLight(std::shared_ptr<LogicalDevice> logicalDevice,
                         std::shared_ptr<const ShadowQuality> shadowQuality,
                         const CommonLightData& commonLightData)
    : Light(std::move(logicalDevice), std::move(shadowQuality), commonLightData, "LightingManager::createPointLight")
  {}

  LightType PointLight::getLightType() const
  {
    return LightType::pointLight;
  }

  LightUniform PointLight::getUniform() const
  {
    return PointLightUniform {
      .position = m_position,
      .range = m_range,
      .color = m_color,
      .shadowMapIndex = unmappedShadowIndex(),
      .ambient = m_ambient,
      .diffuse = m_diffuse,
      .specular = m_specular
    };
  }

  PointLightShadowUniform PointLight::getShadowUniform(const float strength) const
  {
    return {
      .bias = glm::vec4(m_shadowBias.constant, m_shadowBias.slope, m_shadowBias.normalOffset,
                        pointShadowTexelPerDepth(static_cast<float>(getShadowMapExtent().width))),
      .nearPlane = s_shadowNearPlane,
      .range = getEffectiveShadowRange(),
      .filterRadius = getSampledFilterRadius(),
      .strength = strength
    };
  }

  std::array<glm::mat4, 6> PointLight::getLightViewProjectionMatrices() const
  {
    // The planes swapped give reversed depth
    glm::mat4 projection = glm::perspective(
      glm::radians(90.0f),
      1.0f,
      getEffectiveShadowRange(),
      s_shadowNearPlane
    );

    projection[1][1] *= -1;

    const std::array viewMatrices {
      glm::lookAt(m_position, m_position + glm::vec3(1.0, 0.0, 0.0), glm::vec3(0.0,-1.0, 0.0)),
      glm::lookAt(m_position, m_position + glm::vec3(-1.0, 0.0, 0.0), glm::vec3(0.0,-1.0, 0.0)),

      // Y direction order must be swapped for point light shadow maps
      glm::lookAt(m_position, m_position + glm::vec3(0.0,-1.0, 0.0), glm::vec3(0.0, 0.0,-1.0)),
      glm::lookAt(m_position, m_position + glm::vec3(0.0, 1.0, 0.0), glm::vec3(0.0, 0.0, 1.0)),

      glm::lookAt(m_position, m_position + glm::vec3(0.0, 0.0, 1.0), glm::vec3(0.0,-1.0, 0.0)),
      glm::lookAt(m_position, m_position + glm::vec3(0.0, 0.0,-1.0), glm::vec3(0.0,-1.0, 0.0))
    };

    return {
      projection * viewMatrices[0],
      projection * viewMatrices[1],
      projection * viewMatrices[2],
      projection * viewMatrices[3],
      projection * viewMatrices[4],
      projection * viewMatrices[5],
    };
  }

} // vke