#version 450
#extension GL_GOOGLE_include_directive : require
#include "Bloom.glsl"

layout(set = 0, binding = 0) uniform sampler2D sourceLevel;

layout(push_constant) uniform BloomDownsample {
  float invDestWidth;
  float invDestHeight;
} pc;

layout(location = 0) out vec4 outColor;

void main()
{
  vec2 uv = gl_FragCoord.xy * vec2(pc.invDestWidth, pc.invDestHeight);

  outColor = vec4(bloomDownsample13(sourceLevel, uv, 1.0 / vec2(textureSize(sourceLevel, 0))), 0.0);
}
