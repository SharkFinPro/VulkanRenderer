#version 450
#extension GL_GOOGLE_include_directive : require
#include "Bloom.glsl"

layout(set = 0, binding = 0) uniform sampler2D sourceLevel;

layout(push_constant) uniform BloomUpsample {
  float invDestWidth;
  float invDestHeight;
  float radius;
} pc;

layout(location = 0) out vec4 outColor;

// Added onto the level above by blending
void main()
{
  vec2 uv = gl_FragCoord.xy * vec2(pc.invDestWidth, pc.invDestHeight);

  outColor = vec4(bloomUpsampleTent(sourceLevel, uv, pc.radius / vec2(textureSize(sourceLevel, 0))), 0.0);
}
