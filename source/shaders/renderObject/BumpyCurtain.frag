#version 450
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_nonuniform_qualifier : require
#extension GL_EXT_texture_shadow_lod : require
#extension GL_EXT_control_flow_attributes : require
#include "../common/SceneLighting.glsl"
#include "../common/LightWalk.glsl"
#include "../common/Perturb.glsl"
#include "../common/SceneData.glsl"
#include "../common/TwoSided.glsl"

layout(push_constant) uniform BumpyCurtainPC {
  float amplitude;
  float period;
  float shininess;
  float noiseAmplitude;
  float noiseFrequency;
} pc;

layout(set = 3, binding = 0) uniform sampler3D Noise3;

layout(location = 0) in vec3 fragPos;
layout(location = 1) in vec2 fragTexCoord;
layout(location = 2) in vec3 fragNormal;
layout(location = 3) flat in uint fragObject;

layout(location = 0) out vec4 outColor;

void main()
{
  vec4 nvx = texture(Noise3, pc.noiseFrequency * fragPos);
  float angx = nvx.r + nvx.g + nvx.b + nvx.a  -  2.;	// -1. to +1.
  angx *= pc.noiseAmplitude;

  vec4 nvy = texture(Noise3, pc.noiseFrequency * vec3(fragPos.xy, fragPos.z + 0.5));
  float angy = nvy.r + nvy.g + nvy.b + nvy.a  -  2.;	// -1. to +1.
  angy *= pc.noiseAmplitude;

  vec3 n = PerturbNormal2(angx, angy, fragNormal);
  n = normalize(mat3(objects[fragObject].normalMatrix) * n);
  n = twoSidedFragmentNormal(n);

  vec3 fragColor = vec3(1, 1, 1);

  // now use fragColor in the per-fragment lighting equations:
  vec3 result = vec3(0);
  LightWalk points = pointLightWalk(fragPos);

  for (int i = nextLight(points); i >= 0; i = nextLight(points))
  {
    result += StandardPointLightAffect(pointLights[i], fragColor, n, fragPos, camera.position, pc.shininess);
  }

  LightWalk spots = spotLightWalk(fragPos);

  for (int i = nextLight(spots); i >= 0; i = nextLight(spots))
  {
    result += StandardSpotLightAffect(spotLights[i], fragColor, n, fragPos, camera.position, pc.shininess);
  }

  for (int i = 0; i < numDirectionalLights; i++)
  {
    if (!lightsView(directionalLights[i].viewMask, camera.viewMask))
    {
      continue;
    }

    result += StandardDirectionalLightAffect(directionalLights[i], fragColor, n, fragPos, camera.position, pc.shininess);
  }

  outColor = vec4(result, 1.0);
}