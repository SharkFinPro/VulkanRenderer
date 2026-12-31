#version 450
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_nonuniform_qualifier : require
#extension GL_EXT_texture_shadow_lod : require
#extension GL_EXT_control_flow_attributes : require
#include "../common/SceneLighting.glsl"
#include "../common/LightWalk.glsl"
#include "../common/SceneColor.glsl"
#include "../common/SceneData.glsl"
#include "../common/TwoSided.glsl"

layout(push_constant) uniform CurtainPC {
  float amplitude;
  float period;
  float shininess;
} pc;

layout(location = 0) in vec3 fragPos;
layout(location = 1) in vec2 fragTexCoord;
layout(location = 2) in vec3 fragNormal;
// The object's slot in the table, for its normal matrix
layout(location = 3) flat in uint fragObject;

layout(location = 0) out vec4 outColor;

void main()
{
  vec3 fragColor = sceneColor(vec3(0.855, 0.647, 0.125));
  vec3 normal = mat3(objects[fragObject].normalMatrix) * fragNormal;
  normal = twoSidedFragmentNormal(normal);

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