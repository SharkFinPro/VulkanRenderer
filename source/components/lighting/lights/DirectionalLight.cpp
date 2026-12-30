#include "DirectionalLight.h"
#include "LightValues.h"
#include "components/logicalDevice/LogicalDevice.h"

#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <string>

namespace vke {

  DirectionalLight::DirectionalLight(std::shared_ptr<LogicalDevice> logicalDevice,
                                     std::shared_ptr<const ShadowQuality> shadowQuality,
                                     const CommonLightData& commonLightData,
                                     const glm::vec3 direction)
    : Light(std::move(logicalDevice), std::move(shadowQuality), commonLightData,
            "LightingManager::createDirectionalLight"),
      m_direction(normalizedLightDirection(direction, "LightingManager::createDirectionalLight"))
  {}

  glm::vec3 DirectionalLight::getDirection() const
  {
    return m_direction;
  }

  void DirectionalLight::setDirection(const glm::vec3& direction)
  {
    m_direction = normalizedLightDirection(direction, "DirectionalLight::setDirection");
  }

  uint32_t DirectionalLight::getCascadeCount() const
  {
    return m_cascadeCount;
  }

  void DirectionalLight::setCascadeCount(const uint32_t count)
  {
    if (count < 1 || count > s_maxShadowCascades)
    {
      throw std::invalid_argument("DirectionalLight::setCascadeCount: the count must be from 1 to " +
                                  std::to_string(s_maxShadowCascades));
    }

    m_cascadeCount = count;
  }

  float DirectionalLight::getShadowDistance() const
  {
    return m_shadowDistance;
  }

  void DirectionalLight::setShadowDistance(const float distance)
  {
    if (!std::isfinite(distance) || !(distance > 0.0f))
    {
      throw std::invalid_argument("DirectionalLight::setShadowDistance: the distance must be finite and greater than 0");
    }

    m_shadowDistance = distance;
  }

  float DirectionalLight::getCascadeSplitLambda() const
  {
    return m_cascadeSplitLambda;
  }

  void DirectionalLight::setCascadeSplitLambda(const float lambda)
  {
    if (!std::isfinite(lambda) || lambda < 0.0f || lambda > 1.0f)
    {
      throw std::invalid_argument("DirectionalLight::setCascadeSplitLambda: the lambda must be finite and in [0, 1]");
    }

    m_cascadeSplitLambda = lambda;
  }

  DirectionalCascades DirectionalLight::fitCascades(const CascadeCamera& camera,
                                                    const float farPlane,
                                                    const AABB& casterBounds) const
  {
    DirectionalCascades fitted;
    fitted.shadowDistance = std::min(m_shadowDistance, farPlane);

    if (!(fitted.shadowDistance > camera.nearPlane))
    {
      return fitted;
    }

    const uint32_t count = std::min(m_cascadeCount, m_shadowQuality->maxCascades);
    const auto splits = cascadeSplitDistances(camera.nearPlane, fitted.shadowDistance, count, m_cascadeSplitLambda);

    for (uint32_t cascade = 0; cascade < count; ++cascade)
    {
      fitted.cascades[cascade] = fitShadowCascade(m_direction, camera, splits[cascade], splits[cascade + 1],
                                                  getShadowMapExtent().width, casterBounds);
    }

    fitted.count = count;

    return fitted;
  }

  LightType DirectionalLight::getLightType() const
  {
    return LightType::directionalLight;
  }

  LightUniform DirectionalLight::getUniform() const
  {
    return DirectionalLightUniform {
      .direction = m_direction,
      .color = m_color,
      .shadowMapIndex = unmappedShadowIndex(),
      .ambient = m_ambient,
      .diffuse = m_diffuse,
      .specular = m_specular
    };
  }

  DirectionalLightShadowUniform DirectionalLight::getShadowUniform(const DirectionalCascades& cascades,
                                                                   const float strength) const
  {
    DirectionalLightShadowUniform uniform {};

    // The view every cascade's fit used
    uniform.lightView = directionalLightView(m_direction);

    for (uint32_t cascade = 0; cascade < cascades.count; ++cascade)
    {
      const ShadowCascade& fitted = cascades.cascades[cascade];

      uniform.cascadeScales[cascade] = glm::vec4(fitted.mapScale, fitted.texelSize);
      uniform.cascadeOffsets[cascade] = glm::vec4(fitted.mapOffset, 0.0f);
    }

    uniform.bias = glm::vec4(m_shadowBias.constant, m_shadowBias.slope, m_shadowBias.normalOffset, 0.0f);
    uniform.cascadeCount = static_cast<int32_t>(cascades.count);
    uniform.shadowDistance = cascades.shadowDistance;
    uniform.filterRadius = getSampledFilterRadius();
    uniform.strength = strength;

    return uniform;
  }

} // namespace vke
