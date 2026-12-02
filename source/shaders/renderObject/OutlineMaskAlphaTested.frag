#version 450
#extension GL_GOOGLE_include_directive : require
#include "../common/AlphaCutoff.glsl"

layout(set = 1, binding = 0) uniform sampler2D texSampler;

layout(push_constant) uniform PushConstants {
  uint maskValue;
};

layout(location = 0) in vec2 fragTexCoord;
// Written by MousePickingAlphaTested.vert, which this pass shares; the mask has no use for it
layout(location = 1) flat in uint pickId;

layout(location = 0) out uint outMask;

void main()
{
  // The same cutout as the object's own shader, so the mask follows the visible shape
  if (texture(texSampler, fragTexCoord).a < ALPHA_CUTOFF)
  {
    discard;
  }

  outMask = maskValue;
}
