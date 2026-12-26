#version 450
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_nonuniform_qualifier : require
#extension GL_EXT_texture_shadow_lod : require
#extension GL_EXT_control_flow_attributes : require
#include "../common/SceneLighting.glsl"
#include "../common/LightWalk.glsl"
#include "VolumeSurfaceMaterial.glsl"

layout(location = 0) in vec3 fragPos;
layout(location = 1) in vec3 fragNormal;
layout(location = 2) flat in uvec4 fragMaterials;
layout(location = 3) in vec4 fragWeights;

layout(location = 0) out vec4 outColor;

void main()
{
  vec3 albedo;
  vec3 specColor;
  sampleVolumeMaterial(fragPos, fragNormal, fragMaterials, fragWeights, albedo, specColor);

  const vec3 normal = volumeShadingNormal(fragNormal);

  vec3 result = vec3(0);
  LightWalk points = pointLightWalk(fragPos);

  for (int i = nextLight(points); i >= 0; i = nextLight(points))
  {
    float attenuation = lightAttenuation(pointLights[i].range, pointLights[i].position, fragPos);
    if (attenuation <= 0.0)
    {
      continue;
    }

    float shadow = facesLight(normal, fragPos, pointLights[i].position) ? pointLightShadow(i, fragPos, normal) : 0.0;

    // The shadow is a fraction, so the edge of a shadow blends from the shadowed result to the lit one
    result += shadow > 0.0
      ? SpecularMapPointLightAffect(pointLights[i], albedo, specColor, normal, fragPos, camera.position, 32, shadow)
      : ambientLight(pointLights[i].ambient, albedo, pointLights[i].color, attenuation);
  }

  LightWalk spots = spotLightWalk(fragPos);

  for (int i = nextLight(spots); i >= 0; i = nextLight(spots))
  {
    float attenuation = lightAttenuation(spotLights[i].range, spotLights[i].position, fragPos);
    if (attenuation <= 0.0)
    {
      continue;
    }

    // Outside the cone the light adds only its ambient whatever the shadow, so skip the lookup there
    float shadow = !facesLight(normal, fragPos, spotLights[i].position) ? 0.0
                 : !isInSpotlight(spotLights[i], fragPos)               ? 1.0
                                                                         : spotLightShadow(i, fragPos, normal);

    result += shadow > 0.0
      ? SpecularMapSpotLightAffect(spotLights[i], albedo, specColor, normal, fragPos, camera.position, 32, shadow)
      : ambientLight(spotLights[i].ambient, albedo, spotLights[i].color, attenuation);
  }

  for (int i = 0; i < numDirectionalLights; i++)
  {
    DirectionalLight light = directionalLights[i];

    float shadow = facesDirectionalLight(normal, light.direction) ? directionalLightShadow(i, fragPos, normal) : 0.0;

    result += shadow > 0.0
      ? SpecularMapDirectionalLightAffect(light, albedo, specColor, normal, fragPos, camera.position, 32, shadow)
      : ambientLight(light.ambient, albedo, light.color, 1.0);
  }

  outColor = vec4(result, 1.0);
}
