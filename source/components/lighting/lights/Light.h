#ifndef VKE_LIGHT_H
#define VKE_LIGHT_H

#include "components/logicalDevice/DeviceObject.h"
#include "LightRange.h"
#include "LightUniforms.h"
#include "ShadowBias.h"
#include "ShadowFilter.h"
#include "ShadowQuality.h"

#include <glm/vec3.hpp>
#include <vulkan/vulkan_raii.hpp>
#include <cstdint>
#include <memory>
#include <variant>

namespace vke {

  class LogicalDevice;

  // The shadowMapIndex of a light without a shadow map: raster lights it unshadowed, ray tracing still traces its shadows
  inline constexpr int32_t s_noShadowMap = -1;

  // The shadowMapIndex of a light that casts no shadows, traced or not (noShadowsIndex in shaders/common/Lighting.glsl)
  inline constexpr int32_t s_castsNoShadows = -2;

  using LightUniform = std::variant<PointLightUniform, SpotLightUniform, DirectionalLightUniform>;

  enum class LightType {
    pointLight,
    spotLight,
    directionalLight
  };

  struct CommonLightData {
    glm::vec3 position;
    glm::vec3 color;
    float ambient;
    float diffuse;
    float specular;
  };

  class Light : public DeviceObject {
  public:
    // Format of every shadow map image; the shadow pipelines must declare the same depth
    // attachment format. D32Sfloat is also what makes ImageResource mark depth images sampled.
    static constexpr auto s_shadowMapFormat = vk::Format::eD32Sfloat;

    // Near plane of every shadow map projection; a shadow range must lie beyond it
    static constexpr float s_shadowNearPlane = s_lightShadowNearPlane;

    static constexpr float s_defaultShadowRange = 1000.0f;

    // Throws std::invalid_argument, naming function, for a non-finite value in commonLightData
    Light(std::shared_ptr<LogicalDevice> logicalDevice,
          std::shared_ptr<const ShadowQuality> shadowQuality,
          const CommonLightData& commonLightData,
          const char* function);

    // What color and the three intensities mean is defined in LightUnits.h, the same for every light type and shading
    // path: a white matte surface facing the light shows diffuse * color * attenuation, ambient adds the same without
    // facing or shadows, and specular is the highlight's peak. diffuseForBrightness gives the diffuse for a distance.
    [[nodiscard]] glm::vec3 getPosition() const;
    [[nodiscard]] glm::vec3 getColor() const;
    [[nodiscard]] float getAmbient() const;
    [[nodiscard]] float getDiffuse() const;
    [[nodiscard]] float getSpecular() const;

    // These throw std::invalid_argument for a non-finite value and leave the light as it was
    void setPosition(const glm::vec3& position);
    void setColor(const glm::vec3& color);
    void setAmbient(float ambient);
    void setDiffuse(float diffuse);
    void setSpecular(float specular);

    // Of a map of the light's type at the manager's shadow quality (LightingManager::setShadowQuality)
    [[nodiscard]] vk::Extent2D getShadowMapExtent() const;

    // Distance the light reaches; 0 means unbounded and unattenuated. With a range the light falls off with inverse
    // square, windowed smoothly to zero at the range. Without one, smoke and foliage still take less light the farther
    // away it is. A light without a range cannot be culled, so it costs every pixel, froxel and particle it lights;
    // give lights a range when there are many.
    [[nodiscard]] float getRange() const;

    // Throws std::invalid_argument unless range is 0 or finite and greater than s_shadowNearPlane
    void setRange(float range);

    // Distance from the light that its shadow map covers, as set. Fragments beyond it are lit, not shadowed.
    [[nodiscard]] float getShadowRange() const;

    // The shadow range clamped to the light's range, since shadows beyond where the light reaches would never be
    // seen; what the shadow projections, the caster culling and the shaders use
    [[nodiscard]] float getEffectiveShadowRange() const;

    // Throws std::invalid_argument unless range is finite and greater than s_shadowNearPlane
    void setShadowRange(float range);

    // How shadow lookups are moved off the surface (see ShadowBias), in texels of the light's shadow map. Throws
    // std::invalid_argument unless all three are finite and not negative.
    [[nodiscard]] ShadowBias getShadowBias() const;
    void setShadowBias(const ShadowBias& bias);

    // Radius of the percentage-closer filter on the light's shadow lookups, in texels of its shadow map (see
    // ShadowFilter.h); 0 takes a single sample. Throws std::invalid_argument outside [0, s_maxShadowFilterRadius].
    [[nodiscard]] float getShadowFilterRadius() const;
    void setShadowFilterRadius(float texels);

    // Whether the light casts shadows (default true), in raster and ray tracing alike. A light that does not gets no
    // shadow map. Takes effect in the next frame, at no cost beyond the maps the frame then draws.
    [[nodiscard]] bool castsShadows() const;
    void setCastsShadows(bool castsShadows);

    // Never reused, so that it tells a light from one destroyed before it
    [[nodiscard]] uint64_t getId() const;

    [[nodiscard]] virtual LightType getLightType() const = 0;

    [[nodiscard]] virtual LightUniform getUniform() const = 0;

  protected:
    // A light owns none: LightingManager lends it a shadow map
    void destroyVulkanObjects() override;

    // The shadowMapIndex before a map is lent
    [[nodiscard]] int32_t unmappedShadowIndex() const;

    bool m_castsShadows = true;
    float m_shadowRange = s_defaultShadowRange;
    float m_range = 0.0f;
    ShadowBias m_shadowBias;
    float m_shadowFilterRadius = s_defaultShadowFilterRadius;

    // The filter radius the shaders take: 0, a single lookup, with 1 filter sample
    [[nodiscard]] float getSampledFilterRadius() const;
    // The manager's, which it changes in place
    std::shared_ptr<const ShadowQuality> m_shadowQuality;

    glm::vec3 m_position;
    glm::vec3 m_color;
    float m_ambient;
    float m_diffuse;
    float m_specular;

  private:
    uint64_t m_id = takeId();

    [[nodiscard]] static uint64_t takeId();
  };

} // namespace vke

#endif //VKE_LIGHT_H
