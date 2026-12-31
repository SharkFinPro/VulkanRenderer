#ifndef VKE_FOLIAGE_SHADING_GLSL
#define VKE_FOLIAGE_SHADING_GLSL

// How every kind of foliage is shaded, shared by the raster fragment shader (Foliage.frag), the closest hit shader
// (foliage.rchit) and the ray query shading, so all agree. All bind the lighting set at set 1. Foliage takes no shadows
// and has no normal: thin leaves are lit alike from either side. The raster shader walks the lights of its pixel's
// tile, so its position must be the point seen through the pixel. The traced paths, whose points can lie outside the
// view, define VKE_LIGHTS_RAY_HIT and take their lights from HitLights.glsl.
#include "../common/Lighting.glsl"

#include "FoliageCutout.glsl"

// Ray hits declare the block with the rest of its members (rayTracing/HitLights.glsl)
#ifndef VKE_LIGHTS_RAY_HIT
layout(set = 1, binding = 0) uniform PointLightsMetadata {
  int numPointLights;
  int numSpotLights;
  int numDirectionalLights;
};
#endif

#include "../common/LightBuffers.glsl"

#ifdef VKE_LIGHTS_RAY_HIT
// Its own names, since the ray query shading includes this beside HitShading.glsl
struct FoliagePoint {
  vec3 albedo;
  vec3 position;
};

#include "../rayTracing/HitLights.glsl"
#define VKE_FOLIAGE_VIEW_MASK viewCamera.viewMask

vec3 shadeFoliagePointLight(int i, FoliagePoint surface)
{
  return litAtHit(pointLights[i].viewMask) ? SmokePointLightAffect(pointLights[i], surface.albedo, surface.position)
                                           : vec3(0);
}

vec3 shadeFoliageSpotLight(int i, FoliagePoint surface)
{
  return litAtHit(spotLights[i].viewMask) ? SmokeSpotLightAffect(spotLights[i], surface.albedo, surface.position)
                                          : vec3(0);
}

vec3 positionalFoliageLighting(vec3 albedo, vec3 position)
{
  const FoliagePoint surface = FoliagePoint(albedo, position);
  vec3 result = vec3(0);

  if (!lightsFitCullEntries())
  {
    LightTypeWalk points = startHitLights(false);
    for (int i = nextHitLight(points, position); i >= 0; i = nextHitLight(points, position))
    {
      result += shadeFoliagePointLight(i, surface);
    }

    LightTypeWalk spots = startHitLights(true);
    for (int i = nextHitLight(spots, position); i >= 0; i = nextHitLight(spots, position))
    {
      result += shadeFoliageSpotLight(i, surface);
    }

    return result;
  }

  for (int i = 0; i < numPointLights; i++)
  {
    result += shadeFoliagePointLight(i, surface);
  }

  for (int i = 0; i < numSpotLights; i++)
  {
    result += shadeFoliageSpotLight(i, surface);
  }

  return result;
}
#else
// CameraUniform (lights/LightUniforms.h), recorded for each view
layout(set = 1, binding = 3) uniform Camera {
  vec3 position;
  uint lightTileBase; // The view's first word of light tile data
  uint shadowFilterSamples;
  uint specularHighlights;
  uint viewMask;
  uint padding;
} camera;

#define VKE_LIGHTING_SET 1
#define VKE_FOLIAGE_VIEW_MASK camera.viewMask
#include "../common/LightWalk.glsl"

vec3 positionalFoliageLighting(vec3 albedo, vec3 position)
{
  vec3 result = vec3(0);

  LightWalk points = pointLightWalk(position);

  for (int i = nextLight(points); i >= 0; i = nextLight(points))
  {
    result += SmokePointLightAffect(pointLights[i], albedo, position);
  }

  LightWalk spots = spotLightWalk(position);

  for (int i = nextLight(spots); i >= 0; i = nextLight(spots))
  {
    result += SmokeSpotLightAffect(spotLights[i], albedo, position);
  }

  return result;
}
#endif

vec3 foliageLighting(vec3 albedo, vec3 position)
{
  vec3 result = positionalFoliageLighting(albedo, position);

  for (int i = 0; i < numDirectionalLights; i++)
  {
    if (!lightsView(directionalLights[i].viewMask, VKE_FOLIAGE_VIEW_MASK))
    {
      continue;
    }

    result += SmokeDirectionalLightAffect(directionalLights[i], albedo);
  }

  return result;
}

#endif
