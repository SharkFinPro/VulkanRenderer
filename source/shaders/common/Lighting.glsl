#ifndef VKE_LIGHTING_GLSL
#define VKE_LIGHTING_GLSL

#include "LightShading.glsl"

// Whether the highlights are worked out; the rasterized surface shaders take it from the lighting set
// (SceneLighting.glsl), and every other includer works them out
#ifndef VKE_SPECULAR_HIGHLIGHTS
#define VKE_SPECULAR_HIGHLIGHTS true
#endif

// The shadowMapIndex of a light that casts no shadows (s_castsNoShadows in lights/Light.h), for which no shadow ray is
// traced and no cloud is marched either. Any other index below 0 is a light that casts shadows
// but has no map: lit in raster, traced as usual.
const int noShadowsIndex = -2;

// A light entry's shadowMapIndex (packShadowIndex in lights/LightUniforms.h): the index of its map, or below 0
int shadowMapOf(int shadowMapIndex)
{
  return bitfieldExtract(shadowMapIndex, 0, 16);
}

// The cull mask of the shadow rays toward the light (rayTracing/RayViewClasses.h)
uint shadowCullMaskOf(int shadowMapIndex)
{
  return bitfieldExtract(uint(shadowMapIndex), 16, 8);
}

// The six structs below mirror the uniform structs of lights/LightUniforms.h (std430; the lightLayout test compares them).
// A light's entry holds what every shader reads for it, in 64 bytes, and what only a shadow lookup reads is in its type's
// shadow array, entry m belonging to shadow map m.
struct PointLight {
  vec3 position;
  float range; // 0 when the light has no range
  vec3 color;
  int shadowMapIndex; // shadowMapOf gives the index into pointLightShadowMaps and pointLightShadows
  float ambient;
  float diffuse;
  float specular;
  uint viewMask; // The views the light lights (lightsView)
  vec4 tailPadding; // The stride up to 64 bytes
};

struct SpotLight {
  vec3 position;
  float range; // 0 when the light has no range
  vec3 color;
  int shadowMapIndex; // As PointLight, into spotLightShadowMaps and spotLightShadows
  vec3 direction;
  float coneAngle;
  float ambient;
  float diffuse;
  float specular;
  uint viewMask;
};

struct DirectionalLight {
  vec3 direction; // The direction the light travels, normalized
  uint viewMask;
  vec3 color;
  int shadowMapIndex; // As PointLight, into directionalLightShadowMaps and directionalLightShadows
  float ambient;
  float diffuse;
  float specular;
  float padding2;
  vec4 tailPadding; // The stride up to 64 bytes
};

struct PointLightShadow {
  vec4 bias; // ShadowBias (constant, slope, normal offset, all in texels), then the world size of a texel per unit of view depth
  float nearPlane; // Near plane of the shadow projections
  float range; // Distance the shadow map covers; lit beyond it
  float filterRadius; // In texels
  float strength; // Of the map's shadow, 1 full
};

struct SpotLightShadow {
  mat4 lightViewProjection;
  vec4 bias; // As PointLightShadow
  float filterRadius;
  float strength;
  vec2 padding;
};

struct DirectionalLightShadow {
  // A world point's map coordinates in cascade c (xy in [0, 1], z the depth) are
  // (lightView * p).xyz * cascadeScales[c].xyz + cascadeOffsets[c].xyz: one view for the light, a scale and offset per cascade
  mat4 lightView;
  vec4 cascadeScales[4]; // xyz the scale, w the world size of a texel in the cascade
  vec4 cascadeOffsets[4]; // xyz the offset, then 0
  vec4 bias; // ShadowBias (constant, slope, normal offset, all in texels), then 0
  int cascadeCount; // The fitted cascades, 0 when none
  float shadowDistance; // Fragments farther than this from the camera are lit
  float filterRadius;
  float strength;
};

// Whether a light lights a view: their masks share a view (ViewMask::includes)
bool lightsView(uint lightViewMask, uint viewMask)
{
  return (lightViewMask & viewMask) != 0u;
}

// 1 for a light without a range (0). Otherwise inverse square in world units, windowed smoothly to 0 at the range;
// LightRange.h mirrors it on the CPU.
float lightAttenuation(float range, vec3 lightPosition, vec3 fragPos)
{
  if (range <= 0.0)
  {
    return 1.0;
  }

  vec3 toLight = lightPosition - fragPos;
  float distSq = dot(toLight, toLight);
  float rangeSq = range * range;

  if (distSq >= rangeSq)
  {
    return 0.0;
  }

  float ratio = distSq / rangeSq;
  float window = clamp(1.0 - ratio * ratio, 0.0, 1.0);

  return window * window / (distSq + 1.0);
}

// The position a shadow map is looked up at: the fragment moved along its normal and toward the light, by amounts in
// texels (bias is constant, slope, normal offset; texel the world size of a shadow map texel at the fragment). normal and
// toLight are unit vectors. ShadowBias.h mirrors both functions on the CPU.
//
// The move is linear in texel, so it is split: shadowBiasDirection is the move per texel, which depends only on the
// normal, the light and the bias (its square root and division are the expensive part), and a caller looking the same
// fragment up in several maps of one light (the directional cascades, whose texels differ) computes it once.
vec3 shadowBiasDirection(vec3 normal, vec3 toLight, vec3 bias)
{
  const float maxTangent = 10.0;

  float cosTheta = clamp(dot(normal, toLight), 0.0, 1.0);
  float tanTheta = min(sqrt(1.0 - cosTheta * cosTheta) / max(cosTheta, 1e-4), maxTangent);

  return normal * bias.z + toLight * (bias.x + bias.y * tanTheta);
}

vec3 shadowLookupPosition(vec3 fragPos, vec3 normal, vec3 toLight, float texel, vec3 bias)
{
  return fragPos + shadowBiasDirection(normal, toLight, bias) * texel;
}

bool isInSpotlight(SpotLight light, vec3 fragPos)
{
  float cutoffAngle = cos(light.coneAngle);
  vec3 lightToFrag = normalize(fragPos - light.position);

  float theta = dot(lightToFrag, normalize(light.direction));

  return theta >= cutoffAngle;
}

// False where the surface faces away from the light, which then adds no diffuse or specular light whether or not
// anything is in the way, so callers skip the shadow test and take the shadowed result
bool facesLight(vec3 normal, vec3 fragPos, vec3 lightPosition)
{
  return dot(normal, lightPosition - fragPos) > 0.0;
}

// The same for a directional light, whose light vector is the reverse of its direction
bool facesDirectionalLight(vec3 normal, vec3 lightDirection)
{
  return dot(normal, -lightDirection) > 0.0;
}

vec3 getStandardDiffuse(vec3 lightPosition, float lightDiffuse, vec3 fragPos, vec3 normal, vec3 color)
{
  return getDiffuseFromDirection(normalize(lightPosition - fragPos), lightDiffuse, normal, color);
}

vec3 getStandardDirectionalSpecular(vec3 lightDir, float lightSpecular, vec3 cameraPosition, vec3 fragPos, vec3 normal,
                                    float shininess)
{
  if (!VKE_SPECULAR_HIGHLIGHTS)
  {
    return vec3(0);
  }

  return getSpecularFromDirection(lightDir, lightSpecular, cameraPosition, fragPos, normal, shininess);
}

vec3 getStandardSpecular(vec3 lightPosition, float lightSpecular, vec3 cameraPosition, vec3 fragPos, vec3 normal, float shininess)
{
  if (!VKE_SPECULAR_HIGHLIGHTS)
  {
    return vec3(0);
  }

  return getSpecularFromDirection(normalize(lightPosition - fragPos), lightSpecular, cameraPosition, fragPos, normal, shininess);
}

vec3 StandardPointLightAffect(PointLight light,
                              vec3 color,
                              vec3 normal,
                              vec3 fragPos,
                              vec3 cameraPosition,
                              float shininess)
{
  float attenuation = lightAttenuation(light.range, light.position, fragPos);

  if (attenuation <= 0.0)
  {
    return vec3(0);
  }

  vec3 normalizedNormal = normalize(normal);

  vec3 ambient = getStandardAmbient(light.ambient, color);
  vec3 diffuse = getStandardDiffuse(light.position, light.diffuse, fragPos, normalizedNormal, color);
  vec3 specular = getStandardSpecular(light.position, light.specular, cameraPosition, fragPos, normalizedNormal, shininess);

  return combineLight(ambient, diffuse, specular, 1.0, light.color, attenuation);
}

vec3 StandardSpotLightAffect(SpotLight light,
                              vec3 color,
                              vec3 normal,
                              vec3 fragPos,
                              vec3 cameraPosition,
                              float shininess)
{
  float attenuation = lightAttenuation(light.range, light.position, fragPos);

  if (attenuation <= 0.0)
  {
    return vec3(0);
  }

  if (!isInSpotlight(light, fragPos))
  {
    return ambientLight(light.ambient, color, light.color, attenuation);
  }

  vec3 normalizedNormal = normalize(normal);

  vec3 ambient = getStandardAmbient(light.ambient, color);
  vec3 diffuse = getStandardDiffuse(light.position, light.diffuse, fragPos, normalizedNormal, color);
  vec3 specular = getStandardSpecular(light.position, light.specular, cameraPosition, fragPos, normalizedNormal, shininess);

  return combineLight(ambient, diffuse, specular, 1.0, light.color, attenuation);
}

vec3 SpecularMapPointLightAffect(PointLight light,
                                 vec3 color,
                                 vec3 specColor,
                                 vec3 normal,
                                 vec3 fragPos,
                                 vec3 cameraPosition,
                                 float shininess,
                                 float litFraction)
{
  float attenuation = lightAttenuation(light.range, light.position, fragPos);

  if (attenuation <= 0.0)
  {
    return vec3(0);
  }

  vec3 normalizedNormal = normalize(normal);

  vec3 ambient = getStandardAmbient(light.ambient, color);
  vec3 diffuse = getStandardDiffuse(light.position, light.diffuse, fragPos, normalizedNormal, color);
  vec3 specular = getStandardSpecular(light.position, light.specular, cameraPosition, fragPos, normalizedNormal, shininess) * specColor;

  return combineLight(ambient, diffuse, specular, litFraction, light.color, attenuation);
}

vec3 SpecularMapSpotLightAffect(SpotLight light,
                                 vec3 color,
                                 vec3 specColor,
                                 vec3 normal,
                                 vec3 fragPos,
                                 vec3 cameraPosition,
                                 float shininess,
                                 float litFraction)
{
  float attenuation = lightAttenuation(light.range, light.position, fragPos);

  if (attenuation <= 0.0)
  {
    return vec3(0);
  }

  if (!isInSpotlight(light, fragPos))
  {
    return ambientLight(light.ambient, color, light.color, attenuation);
  }

  vec3 normalizedNormal = normalize(normal);

  vec3 ambient = getStandardAmbient(light.ambient, color);
  vec3 diffuse = getStandardDiffuse(light.position, light.diffuse, fragPos, normalizedNormal, color);
  vec3 specular = getStandardSpecular(light.position, light.specular, cameraPosition, fragPos, normalizedNormal, shininess) * specColor;

  return combineLight(ambient, diffuse, specular, litFraction, light.color, attenuation);
}

// Smoke and foliage have no normal or highlight: they take ambient and diffuse as a surface facing the light would
// (LightUnits.glsl). A light reaches them as it reaches surfaces when it has a range, else by a fixed falloff, so that
// smoke still thins out with the distance from an unranged light. LightRange.h mirrors the falloff on the CPU.
float softLightAttenuation(float range, vec3 lightPosition, vec3 fragPos)
{
  if (range > 0.0)
  {
    return lightAttenuation(range, lightPosition, fragPos);
  }

  float dist = length(lightPosition - fragPos);

  return 1.0 / (1.0 + 0.09 * dist + 0.032 * dist * dist);
}

vec3 SmokePointLightAffect(PointLight light, vec3 color, vec3 fragPos)
{
  float attenuation = softLightAttenuation(light.range, light.position, fragPos);

  return (light.ambient + light.diffuse) * color * light.color * attenuation;
}

vec3 SmokeSpotLightAffect(SpotLight light, vec3 color, vec3 fragPos)
{
  float attenuation = softLightAttenuation(light.range, light.position, fragPos);

  if (!isInSpotlight(light, fragPos))
  {
    return (light.ambient) * color * light.color * attenuation;
  }

  return (light.ambient + light.diffuse) * color * light.color * attenuation;
}

vec3 StandardDirectionalLightAffect(DirectionalLight light,
                                    vec3 color,
                                    vec3 normal,
                                    vec3 fragPos,
                                    vec3 cameraPosition,
                                    float shininess)
{
  vec3 lightDir = -light.direction;
  vec3 normalizedNormal = normalize(normal);

  vec3 ambient = getStandardAmbient(light.ambient, color);
  vec3 diffuse = getDiffuseFromDirection(lightDir, light.diffuse, normalizedNormal, color);
  vec3 specular = getStandardDirectionalSpecular(lightDir, light.specular, cameraPosition, fragPos, normalizedNormal,
                                                 shininess);

  return combineLight(ambient, diffuse, specular, 1.0, light.color, 1.0);
}

vec3 SpecularMapDirectionalLightAffect(DirectionalLight light,
                                       vec3 color,
                                       vec3 specColor,
                                       vec3 normal,
                                       vec3 fragPos,
                                       vec3 cameraPosition,
                                       float shininess,
                                       float litFraction)
{
  vec3 lightDir = -light.direction;
  vec3 normalizedNormal = normalize(normal);

  vec3 ambient = getStandardAmbient(light.ambient, color);
  vec3 diffuse = getDiffuseFromDirection(lightDir, light.diffuse, normalizedNormal, color);
  vec3 specular = getStandardDirectionalSpecular(lightDir, light.specular, cameraPosition, fragPos, normalizedNormal,
                                                 shininess) * specColor;

  return combineLight(ambient, diffuse, specular, litFraction, light.color, 1.0);
}

vec3 SmokeDirectionalLightAffect(DirectionalLight light, vec3 color)
{
  return (light.ambient + light.diffuse) * color * light.color;
}

#endif
