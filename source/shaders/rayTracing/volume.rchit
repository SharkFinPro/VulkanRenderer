#version 460
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_ray_tracing : require
#extension GL_EXT_buffer_reference : require
#extension GL_EXT_nonuniform_qualifier : require
#extension GL_EXT_buffer_reference_uvec2 : require
#include "../common/Lighting.glsl"
#include "RayCone.glsl"
#include "RayPayload.glsl"
#include "RayRecursion.glsl"
#include "CloudDensity.glsl"
#include "CloudMarch.glsl"
#include "CloudShadow.glsl"
#include "VolumeHit.glsl"

layout(binding = 0, set = 0) uniform accelerationStructureEXT tlas;

layout(location = 0) rayPayloadInEXT RayPayload payload;

// A shadow ray's payload is a RayPayload too, which object.rahit reads the cone from: hitDistance stays 0 where the ray
// is stopped, and shadow.rmiss makes it -1
layout(location = 1) rayPayloadEXT RayPayload shadow;

hitAttributeEXT vec2 barycentrics;

#include "../common/LightBuffers.glsl"
#include "HitLights.glsl"

// The cone's width at the hit, which the alpha of a cut-out caster is filtered to, as the ray queries' is
float casterConeWidth = 0.0;

void armShadowRay()
{
  shadow.hitDistance = 0.0;
  shadow.coneWidth = casterConeWidth;
  shadow.coneSpread = 0.0;
}

// Starts off the surface along the normal facing the ray, since facing culling is off and a ray from the hit point could
// hit its own triangle again
bool isOccluded(int depth, uint cullMask, vec3 fragPos, vec3 normal, vec3 lightPosition)
{
  if (!canTraceFrom(depth))
  {
    return false;
  }

  const vec3 origin = fragPos + normal * 0.01;
  const vec3 toLight = lightPosition - origin;

  armShadowRay();
  traceRayEXT(
    tlas,
    gl_RayFlagsTerminateOnFirstHitEXT | gl_RayFlagsSkipClosestHitShaderEXT,
    cullMask,
    0,
    0,
    1,
    origin,
    0.001,
    normalize(toLight),
    length(toLight) - 0.001,
    1
  );

  return shadow.hitDistance >= 0.0;
}

// A directional light has no position: the ray along the light vector has no end
bool isOccludedAlongDirection(int depth, uint cullMask, vec3 fragPos, vec3 normal, vec3 toLight)
{
  if (!canTraceFrom(depth))
  {
    return false;
  }

  const vec3 origin = fragPos + normal * 0.01;

  armShadowRay();
  traceRayEXT(
    tlas,
    gl_RayFlagsTerminateOnFirstHitEXT | gl_RayFlagsSkipClosestHitShaderEXT,
    cullMask,
    0,
    0,
    1,
    origin,
    0.001,
    toLight,
    1.0e30,
    1
  );

  return shadow.hitDistance >= 0.0;
}

// The share of a positional light that reaches the surface: none behind a solid, else what the cloud lets through
float litFraction(int depth, uint cullMask, vec3 fragPos, vec3 normal, vec3 lightPosition)
{
  if (isOccluded(depth, cullMask, fragPos, normal, lightPosition))
  {
    return 0.0;
  }

  const vec3 toLight = lightPosition - fragPos;

  return cloudTransmittance(fragPos, normalize(toLight), length(toLight));
}

// The same for a directional light
float litFractionAlongDirection(int depth, uint cullMask, vec3 fragPos, vec3 normal, vec3 toLight)
{
  return isOccludedAlongDirection(depth, cullMask, fragPos, normal, toLight)
         ? 0.0
         : cloudTransmittance(fragPos, toLight, 1.0e30);
}

// What the point and spot lights shade: the hit, and the level it runs at
struct Surface {
  int depth;
  vec3 position;
  vec3 normal;
  vec3 albedo;
  vec3 specular;
};

// What one point light adds at the surface
vec3 shadePointLight(int i, Surface surface)
{
  const int depth = surface.depth;
  const vec3 fragPos = surface.position;
  const vec3 normal = surface.normal;
  const vec3 albedo = surface.albedo;
  const vec3 specColor = surface.specular;

  const PointLight light = pointLights[i];

  float attenuation = lightAttenuation(light.range, light.position, fragPos);
  if (attenuation <= 0.0 || !litAtHit(light.viewMask))
  {
    return vec3(0);
  }

  float lit = 0.0;
  if (facesLight(normal, fragPos, light.position))
  {
    lit = shadowMapOf(light.shadowMapIndex) != noShadowsIndex
            ? litFraction(depth, shadowCullMaskOf(light.shadowMapIndex), fragPos, normal, light.position)
            : 1.0;
  }

  if (lit > 0.0)
  {
    return SpecularMapPointLightAffect(light, albedo, specColor, normal, fragPos, gl_WorldRayOriginEXT, 32, lit);
  }
  else
  {
    return ambientLight(light.ambient, albedo, light.color, attenuation);
  }
}

// What one spot light adds at the surface
vec3 shadeSpotLight(int i, Surface surface)
{
  const int depth = surface.depth;
  const vec3 fragPos = surface.position;
  const vec3 normal = surface.normal;
  const vec3 albedo = surface.albedo;
  const vec3 specColor = surface.specular;

  const SpotLight light = spotLights[i];

  float attenuation = lightAttenuation(light.range, light.position, fragPos);
  if (attenuation <= 0.0 || !litAtHit(light.viewMask))
  {
    return vec3(0);
  }

  float lit = 0.0;
  if (isInSpotlight(light, fragPos) && facesLight(normal, fragPos, light.position))
  {
    lit = shadowMapOf(light.shadowMapIndex) != noShadowsIndex
            ? litFraction(depth, shadowCullMaskOf(light.shadowMapIndex), fragPos, normal, light.position)
            : 1.0;
  }

  if (lit > 0.0)
  {
    return SpecularMapSpotLightAffect(light, albedo, specColor, normal, fragPos, gl_WorldRayOriginEXT, 32, lit);
  }
  else
  {
    return ambientLight(light.ambient, albedo, light.color, attenuation);
  }
}

void main()
{
  // The level this hit runs at, read before any trace below changes the payload
  const int depth = payload.depth;
  casterConeWidth = coneWidthAt(payload.coneWidth, payload.coneSpread, gl_HitTEXT);

  const HitAttributes hit = volumeHitAttributes(gl_InstanceCustomIndexEXT, gl_PrimitiveID, barycentrics,
                                                gl_ObjectToWorldEXT, gl_WorldToObjectEXT, gl_WorldRayDirectionEXT,
                                                casterConeWidth, gl_HitKindEXT == gl_HitKindBackFacingTriangleEXT);
  const vec3 fragPos = hit.position;
  const vec3 normal = hit.normal;
  const vec3 albedo = hit.color;
  const vec3 specColor = hit.specular;

  const Surface surface = Surface(depth, fragPos, normal, albedo, specColor);

  vec3 result = vec3(0);
  if (lightsFitCullEntries())
  {
    for (int i = 0; i < numPointLights; i++)
    {
      result += shadePointLight(i, surface);
    }

    for (int i = 0; i < numSpotLights; i++)
    {
      result += shadeSpotLight(i, surface);
    }
  }
  else
  {
    LightTypeWalk points = startHitLights(false);
    for (int i = nextHitLight(points, fragPos); i >= 0; i = nextHitLight(points, fragPos))
    {
      result += shadePointLight(i, surface);
    }

    LightTypeWalk spots = startHitLights(true);
    for (int i = nextHitLight(spots, fragPos); i >= 0; i = nextHitLight(spots, fragPos))
    {
      result += shadeSpotLight(i, surface);
    }
  }

  for (int i = 0; i < numDirectionalLights; i++)
  {
    const DirectionalLight light = directionalLights[i];
    if (!litAtHit(light.viewMask))
    {
      continue;
    }

    float lit = 0.0;
    if (facesDirectionalLight(normal, light.direction))
    {
      lit = shadowMapOf(light.shadowMapIndex) != noShadowsIndex
            ? litFractionAlongDirection(depth, shadowCullMaskOf(light.shadowMapIndex), fragPos, normal,
                                        -light.direction)
            : 1.0;
    }

    if (lit > 0.0)
    {
      result += SpecularMapDirectionalLightAffect(light, albedo, specColor, normal, fragPos,
                                                  gl_WorldRayOriginEXT, 32, lit);
    }
    else
    {
      result += ambientLight(light.ambient, albedo, light.color, 1.0);
    }
  }

  payload.color = result;
  payload.hitDistance = gl_HitTEXT;
}
