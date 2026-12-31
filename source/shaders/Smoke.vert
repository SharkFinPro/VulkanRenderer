#version 450
#extension GL_GOOGLE_include_directive : require
#include "common/Lighting.glsl"
#include "common/SceneColor.glsl"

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

// CameraUniform (lights/LightUniforms.h), recorded for each view
layout(set = 1, binding = 3) uniform Camera {
  vec3 position;
  uint lightTileBase;
  uint shadowFilterSamples;
  uint specularHighlights;
  uint viewMask;
  uint padding;
} camera;

layout(set = 1, binding = 6) readonly buffer DirectionalLights {
  DirectionalLight directionalLights[];
};

layout(push_constant) uniform PushConstants {
  float pixelScale;
};

layout(set = 0, binding = 3) uniform Transform {
  mat4 view;
  mat4 proj;
} transform;

layout(location = 0) in vec4 inPositionTtl;
layout(location = 1) in vec4 inVelocityColor;

layout(location = 0) flat out vec4 fragColor;

const float TTL = 8.0f;

// A particle is lit at its center, so once for all the pixels of its sprite
vec3 lightParticle(vec3 position, vec3 color)
{
  vec3 result = vec3(0);
  for (int i = 0; i < numPointLights; i++)
  {
    if (lightsView(pointLights[i].viewMask, camera.viewMask))
    {
      result += SmokePointLightAffect(pointLights[i], color, position);
    }
  }

  for (int i = 0; i < numSpotLights; i++)
  {
    if (lightsView(spotLights[i].viewMask, camera.viewMask))
    {
      result += SmokeSpotLightAffect(spotLights[i], color, position);
    }
  }

  for (int i = 0; i < numDirectionalLights; i++)
  {
    if (lightsView(directionalLights[i].viewMask, camera.viewMask))
    {
      result += SmokeDirectionalLightAffect(directionalLights[i], color);
    }
  }

  return result;
}

// No pixel of a sprite shows when its center is past the near or far plane, or half a view width or height outside the
// view (a sprite reaches 10 pixels from its center)
bool isOutOfSight(vec4 clip)
{
  return clip.z < 0.0 || clip.z > clip.w || any(greaterThan(abs(clip.xy), vec2(2.0 * clip.w)));
}

void main()
{
  if (inPositionTtl.w < 0)
  {
    gl_Position = vec4(2.0, 2.0, 2.0, 1.0);
    return;
  }

  vec4 viewPos = transform.view * vec4(inPositionTtl.xyz, 1.0);

  float basePointSize = 7.0;
  float distanceScale = 1.0 / -viewPos.z;

  gl_PointSize = max(clamp(basePointSize * distanceScale, 1.0, 20.0) * pixelScale, 1.0);
  gl_Position = transform.proj * viewPos;

  if (isOutOfSight(gl_Position))
  {
    fragColor = vec4(0.0);
    return;
  }

  const vec3 color = sceneColor(vec3(inVelocityColor.w));
  fragColor = vec4(lightParticle(inPositionTtl.xyz, color), sqrt((TTL - inPositionTtl.w) / TTL));
}