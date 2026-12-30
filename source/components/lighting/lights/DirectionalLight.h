#ifndef VKE_DIRECTIONALLIGHT_H
#define VKE_DIRECTIONALLIGHT_H

#include "DirectionalShadow.h"
#include "Light.h"

namespace vke {

  // A sun: it has a direction and no position or range (the inherited position, range and shadow range are unused).
  // Its shadow is cascaded: the camera frustum out to the shadow distance is split into up to s_maxShadowCascades slices,
  // each fitted by an orthographic map (see fitShadowCascade) in a layer of one 2D array image. fitCascades fits them to a
  // camera, once per view; fragments beyond the shadow distance are lit.
  class DirectionalLight final : public Light {
  public:
    DirectionalLight(std::shared_ptr<LogicalDevice> logicalDevice,
                     std::shared_ptr<const ShadowQuality> shadowQuality,
                     const CommonLightData& commonLightData,
                     glm::vec3 direction);

    // The way the light travels, normalized
    [[nodiscard]] glm::vec3 getDirection() const;

    // Throws std::invalid_argument for a zero-length or non-finite direction
    void setDirection(const glm::vec3& direction);

    // The number of cascades to fit, 1 to s_maxShadowCascades (default 4); no more than ShadowQuality::maxCascades are
    // fitted. Throws std::invalid_argument outside that.
    [[nodiscard]] uint32_t getCascadeCount() const;
    void setCascadeCount(uint32_t count);

    // How far from the camera the shadows reach (default 100); the last cascade ends there. Throws
    // std::invalid_argument unless it is finite and greater than 0.
    [[nodiscard]] float getShadowDistance() const;
    void setShadowDistance(float distance);

    // Blends the logarithmic (1) and uniform (0) distribution of the splits (default 0.75). Throws
    // std::invalid_argument unless it is finite and in [0, 1].
    [[nodiscard]] float getCascadeSplitLambda() const;
    void setCascadeSplitLambda(float lambda);

    // Fits the cascades to the camera. The shadow distance is cut to farPlane; casterBounds is the world box of every
    // shadow caster (may be empty). With nothing between the near plane and that distance no cascade is fitted (count 0).
    [[nodiscard]] DirectionalCascades fitCascades(const CascadeCamera& camera,
                                                  float farPlane,
                                                  const AABB& casterBounds) const;

    // The entry of the light's shadow map, with the cascades a fit gave it and a shadow of that strength
    [[nodiscard]] DirectionalLightShadowUniform getShadowUniform(const DirectionalCascades& cascades,
                                                                float strength) const;

    [[nodiscard]] LightType getLightType() const override;

    [[nodiscard]] LightUniform getUniform() const override;

  private:
    glm::vec3 m_direction = glm::vec3(0, -1, 0);
    uint32_t m_cascadeCount = s_maxShadowCascades;
    float m_shadowDistance = 100.0f;
    float m_cascadeSplitLambda = 0.75f;
  };

} // namespace vke

#endif //VKE_DIRECTIONALLIGHT_H
