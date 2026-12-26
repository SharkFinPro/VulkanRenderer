#ifndef VKE_FOLIAGE_SHADING_GLSL
#define VKE_FOLIAGE_SHADING_GLSL

// How every kind of foliage is shaded, shared by the raster fragment shader (Foliage.frag) and the foliage hit shaders
// (foliage.rahit, foliage.rchit) so both paths agree. Both bind the lighting set at set 1. Foliage takes no shadows and
// has no normal: thin leaves are lit alike from either side. The raster shader walks the lights of its pixel's tile, so
// its position must be the point seen through the pixel; the hit shaders, whose points can lie outside the view, define
// VKE_LIGHTS_UNTILED and walk every light.
#include "../common/Lighting.glsl"

#include "FoliageCutout.glsl"

layout(set = 1, binding = 0) uniform PointLightsMetadata {
  int numPointLights;
  int numSpotLights;
  int numDirectionalLights;
};

layout(set = 1, binding = 1) readonly buffer PointLights {
  PointLight pointLights[];
};

layout(set = 1, binding = 2) readonly buffer SpotLights {
  SpotLight spotLights[];
};

layout(set = 1, binding = 6) readonly buffer DirectionalLights {
  DirectionalLight directionalLights[];
};

#ifndef VKE_LIGHTS_UNTILED
// CameraUniform (lights/LightUniforms.h), recorded for each view
layout(set = 1, binding = 3) uniform Camera {
  vec3 position;
  uint lightTileBase; // The view's first word of light tile data
} camera;
#endif

#define VKE_LIGHTING_SET 1
#include "../common/LightWalk.glsl"

vec3 foliageLighting(vec3 albedo, vec3 position)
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

  for (int i = 0; i < numDirectionalLights; i++)
  {
    result += SmokeDirectionalLightAffect(directionalLights[i], albedo);
  }

  return result;
}

#endif
