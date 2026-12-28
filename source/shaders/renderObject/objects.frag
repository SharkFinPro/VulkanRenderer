#version 450
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_nonuniform_qualifier : require
#extension GL_EXT_texture_shadow_lod : require
#extension GL_EXT_control_flow_attributes : require
#include "../common/SceneLighting.glsl"
#include "../common/LightWalk.glsl"
#include "../common/SurfaceLighting.glsl"
#include "ObjectMaterial.glsl"
#include "../common/TwoSided.glsl"

layout(location = 0) in vec3 fragPos;
layout(location = 4) in vec2 fragTextureCoord;
layout(location = 2) in vec3 fragNormal;
// Written by the shared vertex shader; only some fragment shaders need the object
layout(location = 3) flat in uint fragObject;

layout(location = 0) out vec4 outColor;

void main()
{
  vec3 texColor;
  vec3 specColor;
  sampleObjectMaterial(fragTextureCoord, texColor, specColor);

  const vec3 normal = twoSidedFragmentNormal(fragNormal);
  vec3 shadowNormal = normalize(normal);

  const vec3 result = surfaceLighting(fragPos, uvec2(gl_FragCoord.xy), texColor, specColor, normal, shadowNormal);

  outColor = vec4(result, 1.0);
}
