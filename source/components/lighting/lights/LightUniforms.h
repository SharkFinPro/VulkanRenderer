#ifndef VKE_LIGHTUNIFORMS_H
#define VKE_LIGHTUNIFORMS_H

#include "DirectionalShadow.h"

#include <glm/mat4x4.hpp>
#include <glm/vec2.hpp>
#include <glm/vec3.hpp>
#include <glm/vec4.hpp>
#include <array>
#include <cstddef>
#include <cstdint>

namespace vke {

  // The elements of the light set's std430 storage buffers, mirrored by the structs in shaders/common/Lighting.glsl, and
  // its uniform blocks, mirrored by SceneLighting.glsl and HitLights.glsl (checked by the lightLayout test). A light's
  // entry holds what every shader reads for it, in one 64 byte cache line. What only a shadow lookup reads is in its
  // type's shadow array, entry m belonging to shadow map m.

  // The point lights, and the spot lights, the cull entries hold. A ray traced hit tests them while neither type has
  // more lights, and past that walks the light hierarchy (shaders/rayTracing/HitLights.glsl).
  inline constexpr uint32_t s_lightCulls = 64;

  // A light entry's shadowMapIndex: the map's index (or s_noShadowMap, s_castsNoShadows) in the low 16 bits, signed, and
  // the cull mask of the light's traced shadow rays in the 8 above (Lighting.glsl, shadowMapOf and shadowCullMaskOf)
  [[nodiscard]] constexpr int32_t packShadowIndex(const int32_t map,
                                                  const uint32_t cullMask)
  {
    return static_cast<int32_t>((static_cast<uint32_t>(map) & 0xFFFFu) | (cullMask << 16u));
  }

  // Binding 0 of the light set, a uniform block: the counts of lights, then where a ray traced frame's light
  // hierarchy is (LightHierarchy.h), then the cull entries of the first point and spot lights, whose ranges a hit tests
  // from the constant cache. The entries past a count are zero. A shader may declare only the members
  // up to the last it reads.
  struct LightMetadataUniform {
    int32_t numPointLights;
    int32_t numSpotLights;
    int32_t numDirectionalLights;
    int32_t padding;
    uint64_t lightHierarchyAddress; // The buffer's device address (a uvec2 in GLSL), 0 when the frame has none
    uint32_t pointLightNodes;       // Of the point lights' tree, and below of the spot lights'
    uint32_t spotLightNodes;
    uint32_t rangelessPointLights;  // The listed lights, which have no range
    uint32_t rangelessSpotLights;
    glm::uvec2 lightHierarchyPadding;
    std::array<glm::vec4, s_lightCulls> pointLightCull;
    std::array<glm::vec4, s_lightCulls> spotLightCull;
  };

  // Binding 3 of the light set, a uniform block written for each view (SceneLighting.glsl mirrors it)
  struct CameraUniform {
    glm::vec3 position;
    uint32_t lightTileBase; // The view's first word of light tile data, when it reads light tiles (lights/LightTiles.h)
    uint32_t shadowFilterSamples; // ShadowQuality::filterSamples
    uint32_t specularHighlights; // 0 with LightingDetail::noSpecular
    uint32_t viewMask; // The view's bits (ViewMask); a light whose entry shares none does not light it
    uint32_t padding = 0;
  };

  struct alignas(16) PointLightUniform {
    glm::vec3 position;
    float range; // 0 when the light has no range
    glm::vec3 color;
    int32_t shadowMapIndex; // Into the point light shadow maps and shadows (packShadowIndex)
    float ambient;
    float diffuse;
    float specular;
    uint32_t viewMask = ~0u; // The views the light lights (ViewMask)
    glm::vec4 tailPadding {}; // The stride up to 64
  };

  struct alignas(16) SpotLightUniform {
    glm::vec3 position;
    float range; // 0 when the light has no range
    glm::vec3 color;
    int32_t shadowMapIndex; // Into the spot light shadow maps and shadows (packShadowIndex)
    glm::vec3 direction;
    float coneAngle; // In radians
    float ambient;
    float diffuse;
    float specular;
    uint32_t viewMask = ~0u; // As PointLightUniform
  };

  struct alignas(16) DirectionalLightUniform {
    glm::vec3 direction; // The way the light travels, normalized
    uint32_t viewMask = ~0u; // As PointLightUniform
    glm::vec3 color;
    int32_t shadowMapIndex; // Into the directional light shadow maps and shadows (packShadowIndex)
    float ambient;
    float diffuse;
    float specular;
    float padding2 = 0.0f;
    glm::vec4 tailPadding {}; // The stride up to 64
  };

  struct alignas(16) PointLightShadowUniform {
    glm::vec4 bias; // The ShadowBias (constant, slope, normal offset), then the world size of a texel per unit of view depth
    float nearPlane; // Of the shadow projections
    float range; // Distance the shadow map covers; lit beyond it
    float filterRadius; // In texels
    float strength; // Of the map's shadow, 1 full
  };

  struct alignas(16) SpotLightShadowUniform {
    glm::mat4 lightViewProjection;
    glm::vec4 bias; // As PointLightShadowUniform
    float filterRadius;
    float strength;
    glm::vec2 padding {};
  };

  struct alignas(16) DirectionalLightShadowUniform {
    // The shadow lookups take the light's view once and then a per-axis scale and offset per cascade, rather than a full
    // matrix per cascade (ShadowCascade::mapScale): map coordinates = (lightView * p).xyz * scale.xyz + offset.xyz
    glm::mat4 lightView; // Shared by every cascade
    std::array<glm::vec4, s_maxShadowCascades> cascadeScales; // xyz mapScale, w the world size of a texel; unfitted ones 0
    std::array<glm::vec4, s_maxShadowCascades> cascadeOffsets; // xyz mapOffset, then 0
    glm::vec4 bias; // The ShadowBias (constant, slope, normal offset), then 0
    int32_t cascadeCount; // The fitted cascades, 0 when none
    float shadowDistance; // Fragments farther than this from the camera are lit; the last cascade ends here
    float filterRadius;
    float strength;
  };

  static_assert(offsetof(LightMetadataUniform, lightHierarchyAddress) == 16 &&
                offsetof(LightMetadataUniform, pointLightCull) == 48);
  static_assert(sizeof(CameraUniform) == 32 && offsetof(CameraUniform, lightTileBase) == 12);
  static_assert(sizeof(PointLightUniform) == 64 && sizeof(SpotLightUniform) == 64 &&
                sizeof(DirectionalLightUniform) == 64);
  static_assert(sizeof(PointLightShadowUniform) == 32 && sizeof(SpotLightShadowUniform) == 96 &&
                sizeof(DirectionalLightShadowUniform) == 224 && s_maxShadowCascades == 4);

} // namespace vke

#endif //VKE_LIGHTUNIFORMS_H
