#ifndef VULKANPROJECT_SPOTLIGHT_H
#define VULKANPROJECT_SPOTLIGHT_H

#include "Light.h"

namespace vke {

  class SpotLight final : public Light {
  public:
    SpotLight(std::shared_ptr<LogicalDevice> logicalDevice,
              std::shared_ptr<const ShadowQuality> shadowQuality,
              const CommonLightData& commonLightData);

    // The way the light points, normalized
    [[nodiscard]] glm::vec3 getDirection() const;

    // In degrees, from the axis to the edge of the cone
    [[nodiscard]] float getConeAngle() const;

    // Throws std::invalid_argument for a zero-length or non-finite direction
    void setDirection(const glm::vec3& direction);

    // Throws std::invalid_argument outside [s_minSpotConeAngle, s_maxSpotConeAngle] (see LightValues.h)
    void setConeAngle(float coneAngle);

    [[nodiscard]] LightType getLightType() const override;

    [[nodiscard]] LightUniform getUniform() const override;

    // The entry of the light's shadow map, whose shadow has that strength
    [[nodiscard]] SpotLightShadowUniform getShadowUniform(float strength) const;

    [[nodiscard]] glm::mat4 getLightViewProjectionMatrix() const;

  private:
    glm::vec3 m_direction = glm::vec3(0, -1, 0);
    float m_coneAngle = 15;
  };

} // vke

#endif //VULKANPROJECT_SPOTLIGHT_H