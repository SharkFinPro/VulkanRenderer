#version 450
#extension GL_GOOGLE_include_directive : require
#include "../common/Velocity.glsl"

layout(set = 1, binding = 0) uniform sampler2D texSampler;

layout(location = 0) in vec4 currentClip;
layout(location = 1) in vec4 previousClip;
layout(location = 2) in vec2 fragTexCoord;
layout(location = 3) flat in float fragAlphaCutoff;

layout(location = 0) out vec2 outVelocity;

void main()
{
  // The cutout the main pass makes, for the textured plane and the cut-out objects
  if (texture(texSampler, fragTexCoord).a < fragAlphaCutoff)
  {
    discard;
  }

  outVelocity = velocityFromClip(currentClip, previousClip);
}
