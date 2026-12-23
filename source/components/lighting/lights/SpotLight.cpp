#include "SpotLight.h"
#include "LightValues.h"
#include "components/logicalDevice/LogicalDevice.h"
#include "components/renderingManager/ImageResource.h"

#include <glm/ext/matrix_transform.hpp>
#include <glm/gtc/type_ptr.hpp>

namespace vke {

  SpotLight::SpotLight(std::shared_ptr<LogicalDevice> logicalDevice,
                       const CommonLightData& commonLightData,
                       const vk::CommandPool commandPool)
    : Light(std::move(logicalDevice), commonLightData, "LightingManager::createSpotLight")
  {
    SpotLight::createShadowMap(commandPool);
  }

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
      .ambient = m_ambient,
      .color = m_color,
      .diffuse = m_diffuse,
      .direction = m_direction,
      .specular = m_specular,
      .coneAngle = glm::radians(m_coneAngle),
      .shadowRange = getEffectiveShadowRange(),
      .shadowMapIndex = -1,
      .range = m_range,
      .shadowBias = glm::vec4(m_shadowBias.constant, m_shadowBias.slope, m_shadowBias.normalOffset,
                              spotShadowTexelPerDepth(m_coneAngle * 2.0f, static_cast<float>(m_shadowMapExtent.width))),
      .shadowFilter = glm::vec4(m_shadowFilterRadius, 0.0f, 0.0f, 0.0f),
      .lightViewProjection = getLightViewProjectionMatrix()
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

  void SpotLight::createShadowMap(const vk::CommandPool commandPool)
  {
    if (!m_castsShadows)
    {
      return;
    }

    ImageResourceConfig imageResourceConfig {
      .imageResourceType = ImageResourceType::Depth,
      .logicalDevice = m_logicalDevice,
      .extent = m_shadowMapExtent,
      .commandPool = commandPool,
      .depthFormat = s_shadowMapFormat,
      .numSamples = vk::SampleCountFlagBits::e1
    };

    m_shadowMapDepthImageResource = std::make_shared<ImageResource>(imageResourceConfig);
  }

} // vke