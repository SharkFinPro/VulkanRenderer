#version 450
#extension GL_GOOGLE_include_directive : require
#include "FoliageCutout.glsl"
#include "../common/Velocity.glsl"

// Shared by every foliage kind's velocity pipeline. The single sample pass cuts out what Foliage.frag draws at all
// (alpha at or above FOLIAGE_DISCARD_ALPHA) instead of blending by alpha.
layout(set = 0, binding = 1) uniform sampler2D leafTexture;

layout(location = 0) in vec2 fragTexCoord;
layout(location = 1) in vec4 currentClip;
layout(location = 2) in vec4 previousClip;

layout(location = 0) out vec2 outVelocity;

void main()
{
  if (texture(leafTexture, fragTexCoord).a < FOLIAGE_DISCARD_ALPHA)
  {
    discard;
  }

  outVelocity = velocityFromClip(currentClip, previousClip);
}
