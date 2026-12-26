#version 450
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_nonuniform_qualifier : require
#extension GL_EXT_texture_shadow_lod : require
#extension GL_EXT_control_flow_attributes : require
#include "../common/SceneLighting.glsl"
#include "../common/LightWalk.glsl"

layout(set = 1, binding = 0) uniform sampler2D texSampler;
layout(set = 1, binding = 1) uniform sampler2D specSampler;

layout(location = 0) in vec3 fragPos;
layout(location = 1) in vec2 fragTexCoord;
layout(location = 2) in vec3 fragNormal;
// Written by the shared vertex shader; only some fragment shaders need the object
layout(location = 3) flat in uint fragObject;

layout(location = 0) out vec4 outColor;

void main()
{
  vec3 texColor = texture(texSampler, fragTexCoord).rgb;
  vec3 specColor = texture(specSampler, fragTexCoord).rgb;

  vec3 shadowNormal = normalize(fragNormal);

  vec3 result = vec3(0);

  LightWalk points = pointLightWalk(fragPos);

  for (int i = nextLight(points); i >= 0; i = nextLight(points))
  {
    // Decides the picture: the walk can hold lights that do not reach this fragment
    float attenuation = lightAttenuation(pointLights[i].range, pointLights[i].position, fragPos);
    if (attenuation <= 0.0)
    {
      continue;
    }

    PointLight light = pointLights[i];

    float shadow = facesLight(fragNormal, fragPos, light.position) ? pointLightShadow(i, fragPos, shadowNormal) : 0.0;

    // The shadow is a fraction, so the edge of a shadow blends from the shadowed result to the lit one
    result += shadow > 0.0
      ? SpecularMapPointLightAffect(light, texColor, specColor, fragNormal, fragPos, camera.position, 32, shadow)
      : ambientLight(light.ambient, texColor, light.color, attenuation);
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
    float shadow = !facesLight(fragNormal, fragPos, spotLights[i].position) ? 0.0
                 : !isInSpotlight(spotLights[i], fragPos)               ? 1.0
                                                                         : spotLightShadow(i, fragPos, shadowNormal);

    result += shadow > 0.0
      ? SpecularMapSpotLightAffect(spotLights[i], texColor, specColor, fragNormal, fragPos, camera.position, 32, shadow)
      : ambientLight(spotLights[i].ambient, texColor, spotLights[i].color, attenuation);
  }

  for (int i = 0; i < numDirectionalLights; i++)
  {
    DirectionalLight light = directionalLights[i];

    float shadow = facesDirectionalLight(fragNormal, light.direction) ? directionalLightShadow(i, fragPos, shadowNormal) : 0.0;

    result += shadow > 0.0
      ? SpecularMapDirectionalLightAffect(light, texColor, specColor, fragNormal, fragPos, camera.position, 32, shadow)
      : ambientLight(light.ambient, texColor, light.color, 1.0);
  }

  outColor = vec4(result, 1.0);
}
