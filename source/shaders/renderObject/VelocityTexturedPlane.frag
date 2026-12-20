#version 450
#extension GL_GOOGLE_include_directive : require
#include "../common/AlphaCutoff.glsl"
#include "../common/Velocity.glsl"

layout(set = 1, binding = 0) uniform sampler2D texSampler;

layout(location = 0) in vec4 currentClip;
layout(location = 1) in vec4 previousClip;
layout(location = 2) in vec2 fragTexCoord;

layout(location = 0) out vec2 outVelocity;

void main()
{
  // The cutout TexturedPlane.frag makes
  if (texture(texSampler, fragTexCoord).a < ALPHA_CUTOFF)
  {
    discard;
  }

  outVelocity = velocityFromClip(currentClip, previousClip);
}
