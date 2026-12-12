#version 450
#extension GL_GOOGLE_include_directive : require
#include "ParticleParams.glsl"

layout(set = 1, binding = 0) uniform Camera {
  mat4 view;
  mat4 proj;
} camera;

// One instance per particle, straight from the simulation's buffer
layout(location = 0) in vec4 inPositionAge;
layout(location = 1) in vec4 inVelocityLifetime;
layout(location = 2) in vec4 inSizeRotationSpin;

layout(location = 0) out vec2 fragUv;
layout(location = 1) out vec4 fragColor;

const vec2 CORNERS[6] = vec2[](
  vec2(-1.0, -1.0), vec2(1.0, -1.0), vec2(1.0, 1.0),
  vec2(-1.0, -1.0), vec2(1.0, 1.0), vec2(-1.0, 1.0)
);

void main()
{
  vec2 corner = CORNERS[gl_VertexIndex];

  fragUv = corner;
  fragColor = vec4(0.0);

  // A dead particle is moved out of the clip volume
  if (inPositionAge.w >= inVelocityLifetime.w)
  {
    gl_Position = vec4(2.0, 2.0, 2.0, 1.0);
    return;
  }

  float t = inPositionAge.w / inVelocityLifetime.w;
  float size = inSizeRotationSpin.x * evaluateSizeCurve(t);

  vec3 center = hasFlag(PARTICLE_FLAG_LOCAL_SPACE)
    ? (params.model * vec4(inPositionAge.xyz, 1.0)).xyz
    : inPositionAge.xyz;

  float c = cos(inSizeRotationSpin.y);
  float s = sin(inSizeRotationSpin.y);
  vec2 rotated = vec2(c * corner.x - s * corner.y, s * corner.x + c * corner.y);

  vec4 viewPos = camera.view * vec4(center, 1.0);
  viewPos.xy += rotated * size * 0.5;

  gl_Position = camera.proj * viewPos;
  fragColor = evaluateGradient(t);
}
