#version 450
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_nonuniform_qualifier : require
#extension GL_EXT_texture_shadow_lod : require
#extension GL_EXT_control_flow_attributes : require
#include "../common/SceneLighting.glsl"
#include "../common/LightWalk.glsl"
#include "../common/SceneColor.glsl"
#include "../common/TwoSided.glsl"

layout(push_constant) uniform PushConstants {
  float shininess;
  float sDiameter;
  float tDiameter;
  float blendFactor;
} pc;

layout(location = 0) in vec3 fragPos;
layout(location = 1) in vec2 fragTexCoord;
layout(location = 2) in vec3 fragNormal;
// Written by the shared vertex shader; only some fragment shaders need the object
layout(location = 3) flat in uint fragObject;

layout(location = 0) out vec4 outColor;

const vec3 OBJECTCOLOR = vec3(1, 1, 1);
const vec3 ELLIPSECOLOR = vec3(0.6235, 0.8863, 0.7490);

void main()
{
  // blend OBJECTCOLOR and ELLIPSECOLOR by using the ellipse equation to decide how close
  // 	this fragment is to the ellipse border:

  int numins = int(fragTexCoord.s / pc.sDiameter);
  int numint = int(fragTexCoord.t / pc.tDiameter);

  // Calculate ellipse equation
  float Ar = pc.sDiameter / 2.0;
  float Br = pc.tDiameter / 2.0;

  float sc = numins * pc.sDiameter + Ar;
  float tc = numint * pc.tDiameter + Br;

  float dist = pow((fragTexCoord.s - sc) / Ar, 2.0) + pow((fragTexCoord.t - tc) / Br, 2.0);

  // Smooth blending based on ellipse distance
  float t = smoothstep(1.0 - pc.blendFactor, 1.0 + pc.blendFactor, dist);
  vec3 fragColor = sceneColor(mix(ELLIPSECOLOR, OBJECTCOLOR, t));

  const vec3 normal = twoSidedFragmentNormal(fragNormal);

  // now use fragColor in the per-fragment lighting equations:
  vec3 result = vec3(0);
  LightWalk points = pointLightWalk(fragPos);

  for (int i = nextLight(points); i >= 0; i = nextLight(points))
  {
    result += StandardPointLightAffect(pointLights[i], fragColor, normal, fragPos, camera.position, pc.shininess);
  }

  LightWalk spots = spotLightWalk(fragPos);

  for (int i = nextLight(spots); i >= 0; i = nextLight(spots))
  {
    result += StandardSpotLightAffect(spotLights[i], fragColor, normal, fragPos, camera.position, pc.shininess);
  }

  for (int i = 0; i < numDirectionalLights; i++)
  {
    if (!lightsView(directionalLights[i].viewMask, camera.viewMask))
    {
      continue;
    }

    result += StandardDirectionalLightAffect(directionalLights[i], fragColor, normal, fragPos, camera.position, pc.shininess);
  }

  outColor = vec4(result, 1.0);
}