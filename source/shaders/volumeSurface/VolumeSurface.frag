#version 450
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_nonuniform_qualifier : require
#extension GL_EXT_texture_shadow_lod : require
#extension GL_EXT_control_flow_attributes : require
#include "../common/SceneLighting.glsl"
#include "../common/LightWalk.glsl"
#include "../common/SurfaceLighting.glsl"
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

  const vec3 result = surfaceLighting(fragPos, uvec2(gl_FragCoord.xy), albedo, specColor, normal,
                                      normal);

  outColor = vec4(result, 1.0);
}
