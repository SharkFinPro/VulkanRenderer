#ifndef VKE_FOLIAGE_SHADING_GLSL
#define VKE_FOLIAGE_SHADING_GLSL

// How every kind of foliage is shaded, shared by the raster fragment shader (Foliage.frag) and the foliage hit shaders
// (foliage.rahit, foliage.rchit) so both paths agree. Both bind the lighting set at set 1. Foliage takes no shadows and
// has no normal: thin leaves are lit alike from either side.
#include "../common/Lighting.glsl"

// Leaf texels below this alpha are not drawn at all; the rest are blended over what is behind them by their alpha
const float FOLIAGE_DISCARD_ALPHA = 0.1;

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

vec3 foliageLighting(vec3 albedo, vec3 position)
{
  vec3 result = vec3(0);

  for (int i = 0; i < numPointLights; i++)
  {
    result += SmokePointLightAffect(pointLights[i], albedo, position);
  }

  for (int i = 0; i < numSpotLights; i++)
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
