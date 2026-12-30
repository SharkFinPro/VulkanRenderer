#include "SpotLight.h"
#include "LightValues.h"
#include "components/logicalDevice/LogicalDevice.h"

#include <glm/ext/matrix_transform.hpp>
#include <glm/gtc/type_ptr.hpp>

namespace vke {

  SpotLight::SpotLight(std::shared_ptr<LogicalDevice> logicalDevice,
                       std::shared_ptr<const ShadowQuality> shadowQuality,
                       const CommonLightData& commonLightData)
    : Light(std::move(logicalDevice), std::move(shadowQuality), commonLightData, "LightingManager::createSpotLight")
  {}

  glm::vec3 SpotLight::getDirection() const
  {
    return m_direction;
  }

  float SpotLight::getConeAngle() const
  {
    return m_coneAngle;
  }

  void SpotLight::setDirection(const glm::vec3& direction)
  {
    m_direction = normalizedLightDirection(direction, "SpotLight::setDirection");
  }

  void SpotLight::setConeAngle(const float coneAngle)
  {
    requireSpotConeAngle(coneAngle, "SpotLight::setConeAngle");

    m_coneAngle = coneAngle;
  }

  LightType SpotLight::getLightType() const
  {
    return LightType::spotLight;
  }

  LightUniform SpotLight::getUniform() const
  {
    return SpotLightUniform {
      .position = m_position,
      .range = m_range,
      .color = m_color,
      .shadowMapIndex = unmappedShadowIndex(),
      .direction = m_direction,
      .coneAngle = glm::radians(m_coneAngle),
      .ambient = m_ambient,
      .diffuse = m_diffuse,
      .specular = m_specular
    };
  }

  SpotLightShadowUniform SpotLight::getShadowUniform(const float strength) const
  {
    return {
      .lightViewProjection = getLightViewProjectionMatrix(),
      .bias = glm::vec4(m_shadowBias.constant, m_shadowBias.slope, m_shadowBias.normalOffset,
                        spotShadowTexelPerDepth(m_coneAngle * 2.0f, static_cast<float>(getShadowMapExtent().width))),
      .filterRadius = getSampledFilterRadius(),
      .strength = strength
    };
  }

  glm::mat4 SpotLight::getLightViewProjectionMatrix() const
  {
    const glm::vec3 up = std::abs(m_direction.y) > 0.99f
                         ? glm::vec3(1, 0, 0)
                         : glm::vec3(0, 1, 0);

    const glm::mat4 view = glm::lookAt(
      m_position,
      m_position + m_direction,
      up
    );

    const float fov = m_coneAngle * 2.0f;
    glm::mat4 proj = glm::perspective(
      glm::radians(fov),
      1.0f,
      s_shadowNearPlane,
      getEffectiveShadowRange()
    );

    proj[1][1] *= -1;

    return proj * view;
  }

} // vke