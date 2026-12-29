#version 450
#extension GL_GOOGLE_include_directive : require
#include "CutoutPixel.glsl"

layout(set = 1, binding = 0) uniform sampler2D texSampler;

layout(location = 0) in vec2 fragTexCoord;
layout(location = 1) flat in uint objectID;

layout(location = 0) out uvec4 outColor;

void main()
{
  if (isCutOut(texture(texSampler, fragTexCoord).a))
  {
    discard;
  }

  // Same layout as MousePicking.frag: object, triangle within its draw, and the exact depth.
  outColor = uvec4(objectID, uint(gl_PrimitiveID), floatBitsToUint(gl_FragCoord.z), 0u);
}
