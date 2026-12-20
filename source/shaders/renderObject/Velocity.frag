#version 450
#extension GL_GOOGLE_include_directive : require
#include "../common/Velocity.glsl"

// Writes the velocity of an opaque fragment. Shared by every velocity pipeline without a cutout.

layout(location = 0) in vec4 currentClip;
layout(location = 1) in vec4 previousClip;

layout(location = 0) out vec2 outVelocity;

void main()
{
  outVelocity = velocityFromClip(currentClip, previousClip);
}
