#ifndef VKE_LIGHT_H
#define VKE_LIGHT_H

#include "DirectionalShadow.h"
#include "components/logicalDevice/DeviceObject.h"
#include "LightRange.h"
#include "ShadowBias.h"
#include "ShadowFilter.h"

#include <glm/vec3.hpp>
#include <glm/vec4.hpp>
#include <glm/mat4x4.hpp>
#include <vulkan/vulkan_raii.hpp>
#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <variant>

namespace vke {

  class LogicalDevice;

  // The shadowMapIndex of a light without a shadow map: raster lights it unshadowed, ray tracing still traces its shadows
  inline constexpr int32_t s_noShadowMap = -1;

  // The shadowMapIndex of a light that casts no shadows, traced or not (noShadowsIndex in shaders/common/Lighting.glsl)
  inline constexpr int32_t s_castsNoShadows = -2;

  // The fields a ray tracing hit shader reads for every light (position, range, color, the three intensities, and a
  // spot light's direction and cone) come first, in the first 64 bytes, and the stride is a multiple of 64, so one
  // light's hot data is one cache line; the shadow data and matrices a hit shader never reads follow.
  struct alignas(16) PointLightUniform {
    glm::vec3 position;
    float shadowNearPlane;
    glm::vec3 color;
    int32_t shadowMapIndex; // Into the point light shadow maps, or s_noShadowMap or s_castsNoShadows

    float ambient;
    float diffuse;
    float specular;
    float shadowRange;
    float range; // 0 when the light has no range

    alignas(16) glm::vec4 shadowBias; // The ShadowBias (constant, slope, normal offset), then the world size of a texel per unit of view depth
    alignas(16) glm::vec4 shadowFilter; // The filter radius in texels, the strength of the map's shadow (1 full), 0, 0

    std::array<glm::mat4, 6> lightViewProjections;

    std::array<float, 8> padding{}; // The stride up to a multiple of 64
  };

  struct alignas(16) SpotLightUniform {
    glm::vec3 position;
    float ambient;
    glm::vec3 color;
    float diffuse;
    glm::vec3 direction;
    float specular;
    float coneAngle;
    float shadowRange;
    int32_t shadowMapIndex; // Into the spot light shadow maps, or s_noShadowMap or s_castsNoShadows
    float range; // 0 when the light has no range

    alignas(16) glm::vec4 shadowBias; // The ShadowBias (constant, slope, normal offset), then the world size of a texel per unit of view depth
    alignas(16) glm::vec4 shadowFilter; // The filter radius in texels, the strength of the map's shadow (1 full), 0, 0

    glm::mat4 lightViewProjection;

    std::array<float, 8> padding{}; // The stride up to a multiple of 64
  };

  struct alignas(16) DirectionalLightUniform {
    // The shadow lookups take the light's view once and then a per-axis scale and offset per cascade, rather than a full
    // matrix per cascade (ShadowCascade::mapScale): map coordinates = (lightView * p).xyz * scale.xyz + offset.xyz
    glm::mat4 lightView; // Shared by every cascade
    std::array<glm::vec4, s_maxShadowCascades> cascadeScales; // xyz mapScale, w the world size of a texel; unfitted ones 0
    std::array<glm::vec4, s_maxShadowCascades> cascadeOffsets; // xyz mapOffset, then 0
    glm::vec3 direction; // The way the light travels, normalized
    float ambient;
    glm::vec3 color;
    float diffuse;
    float specular;
    int32_t shadowMapIndex; // Into the directional light shadow maps, or s_noShadowMap or s_castsNoShadows
    int32_t cascadeCount; // The fitted cascades, 0 when none
    float shadowDistance; // Fragments farther than this from the camera are lit; the last cascade ends here

    alignas(16) glm::vec4 shadowBias; // The ShadowBias (constant, slope, normal offset), then 0
    alignas(16) glm::vec4 shadowFilter; // The filter radius in texels, the strength of the map's shadow (1 full), 0, 0
  };

  // All three are arrays in shader storage buffers, mirrored by the structs in shaders/common/Lighting.glsl
  static_assert(sizeof(PointLightUniform) == 512 && offsetof(PointLightUniform, position) == 0 &&
                offsetof(PointLightUniform, color) == 16 && offsetof(PointLightUniform, shadowMapIndex) == 28 &&
                offsetof(PointLightUniform, ambient) == 32 && offsetof(PointLightUniform, shadowRange) == 44 &&
                offsetof(PointLightUniform, range) == 48 && offsetof(PointLightUniform, shadowBias) == 64 &&
                offsetof(PointLightUniform, shadowFilter) == 80 &&
                offsetof(PointLightUniform, lightViewProjections) == 96);
  static_assert(sizeof(DirectionalLightUniform) == 272 && s_maxShadowCascades == 4 &&
                offsetof(DirectionalLightUniform, cascadeScales) == 64 &&
                offsetof(DirectionalLightUniform, cascadeOffsets) == 128 &&
                offsetof(DirectionalLightUniform, direction) == 192 && offsetof(DirectionalLightUniform, ambient) == 204 &&
                offsetof(DirectionalLightUniform, color) == 208 && offsetof(DirectionalLightUniform, diffuse) == 220 &&
                offsetof(DirectionalLightUniform, specular) == 224 &&
                offsetof(DirectionalLightUniform, shadowMapIndex) == 228 &&
                offsetof(DirectionalLightUniform, cascadeCount) == 232 &&
                offsetof(DirectionalLightUniform, shadowDistance) == 236 &&
                offsetof(DirectionalLightUniform, shadowBias) == 240 &&
                offsetof(DirectionalLightUniform, shadowFilter) == 256);
  static_assert(sizeof(SpotLightUniform) == 192 && offsetof(SpotLightUniform, position) == 0 &&
                offsetof(SpotLightUniform, color) == 16 && offsetof(SpotLightUniform, direction) == 32 &&
                offsetof(SpotLightUniform, coneAngle) == 48 && offsetof(SpotLightUniform, shadowRange) == 52 &&
                offsetof(SpotLightUniform, shadowMapIndex) == 56 && offsetof(SpotLightUniform, range) == 60 &&
                offsetof(SpotLightUniform, shadowBias) == 64 && offsetof(SpotLightUniform, shadowFilter) == 80 &&
                offsetof(SpotLightUniform, lightViewProjection) == 96);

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
    static constexpr float s_shadowNearPlane = 0.1f;

    static constexpr float s_defaultShadowRange = 1000.0f;

    // Side of a point light's cube faces and of a spot light's shadow map, in texels
    static constexpr uint32_t s_shadowMapSize = 1024;

    // Throws std::invalid_argument, naming function, for a non-finite value in commonLightData
    Light(std::shared_ptr<LogicalDevice> logicalDevice,
          const CommonLightData& commonLightData,
          const char* function);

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

    [[nodiscard]] vk::Extent2D getShadowMapExtent() const;

    // Distance the light reaches; 0 means unbounded and unattenuated. With a range the light falls off with inverse
    // square, windowed smoothly to zero at the range.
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
    vk::Extent2D m_shadowMapExtent = {
      s_shadowMapSize,
      s_shadowMapSize
    };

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
