#include "Light.h"
#include "LightValues.h"
#include "components/logicalDevice/LogicalDevice.h"
#include "components/renderingManager/ImageResource.h"

#include <cmath>
#include <stdexcept>
#include <string>

namespace vke {

  Light::Light(std::shared_ptr<LogicalDevice> logicalDevice,
               const CommonLightData& commonLightData,
               const char* function)
    : DeviceObject(std::move(logicalDevice), ResourceKind::light), m_position(commonLightData.position),
      m_color(commonLightData.color), m_ambient(commonLightData.ambient), m_diffuse(commonLightData.diffuse), m_specular(commonLightData.specular)
  {
    requireFinite(m_position, function, "position");
    requireFinite(m_color, function, "color");
    requireFinite(m_ambient, function, "ambient");
    requireFinite(m_diffuse, function, "diffuse");
    requireFinite(m_specular, function, "specular");
  }

  Light::~Light()
  {
    if (m_logicalDevice)
    {
      m_logicalDevice->retire(std::move(m_shadowMapDepthImageResource));
    }
  }

  void Light::destroyVulkanObjects()
  {
    if (m_shadowMapDepthImageResource)
    {
      m_shadowMapDepthImageResource->release();
      m_shadowMapDepthImageResource.reset();
    }
  }

  glm::vec3 Light::getPosition() const
  {
    return m_position;
  }

  glm::vec3 Light::getColor() const
  {
    return m_color;
  }

  float Light::getAmbient() const
  {
    return m_ambient;
  }

  float Light::getDiffuse() const
  {
    return m_diffuse;
  }

  float Light::getSpecular() const
  {
    return m_specular;
  }

  void Light::setPosition(const glm::vec3& position)
  {
    requireFinite(position, "Light::setPosition", "position");

    m_position = position;
  }

  void Light::setColor(const glm::vec3& color)
  {
    requireFinite(color, "Light::setColor", "color");

    m_color = color;
  }

  void Light::setAmbient(const float ambient)
  {
    requireFinite(ambient, "Light::setAmbient", "ambient");

    m_ambient = ambient;
  }

  void Light::setDiffuse(const float diffuse)
  {
    requireFinite(diffuse, "Light::setDiffuse", "diffuse");

    m_diffuse = diffuse;
  }

  void Light::setSpecular(const float specular)
  {
    requireFinite(specular, "Light::setSpecular", "specular");

    m_specular = specular;
  }

  vk::Extent2D Light::getShadowMapExtent() const
  {
    return m_shadowMapExtent;
  }

  float Light::getRange() const
  {
    return m_range;
  }

  void Light::setRange(const float range)
  {
    if (!isValidLightRange(range, s_shadowNearPlane))
    {
      throw std::invalid_argument("Light::setRange: the range must be 0 or finite and greater than " +
                                  lightValueText(s_shadowNearPlane) + ", the shadow near plane");
    }

    m_range = range;
  }

  float Light::getShadowRange() const
  {
    return m_shadowRange;
  }

  float Light::getEffectiveShadowRange() const
  {
    return effectiveShadowRange(m_shadowRange, m_range);
  }

  void Light::setShadowRange(const float range)
  {
    if (!std::isfinite(range) || !(range > s_shadowNearPlane))
    {
      throw std::invalid_argument("Light::setShadowRange: the range must be finite and greater than " +
                                  lightValueText(s_shadowNearPlane) + ", the shadow near plane");
    }

    m_shadowRange = range;
  }

  ShadowBias Light::getShadowBias() const
  {
    return m_shadowBias;
  }

  void Light::setShadowBias(const ShadowBias& bias)
  {
    if (!isValidShadowBias(bias))
    {
      throw std::invalid_argument("Light::setShadowBias: the terms must be finite and not negative");
    }

    m_shadowBias = bias;
  }

  float Light::getShadowFilterRadius() const
  {
    return m_shadowFilterRadius;
  }

  void Light::setShadowFilterRadius(const float texels)
  {
    if (!isValidShadowFilterRadius(texels))
    {
      throw std::invalid_argument("Light::setShadowFilterRadius: the radius must be between 0 and " +
                                  lightValueText(s_maxShadowFilterRadius) + " texels");
    }

    m_shadowFilterRadius = texels;
  }

  std::shared_ptr<ImageResource> Light::getShadowMapDepthImageResource() const
  {
    return m_shadowMapDepthImageResource;
  }

  bool Light::castsShadows() const
  {
    return m_castsShadows;
  }

} // namespace vke