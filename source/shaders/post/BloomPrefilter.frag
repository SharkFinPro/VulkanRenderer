#version 450
#extension GL_GOOGLE_include_directive : require
#include "Bloom.glsl"

layout(set = 0, binding = 0) uniform sampler2D sceneImage;

// The exposure the average pass wrote; read only when pc.automaticExposure is set
layout(std430, set = 1, binding = 2) readonly buffer Exposure {
  float adaptedLogLuminance;
  float scale;
  uint initialized;
} exposure;

layout(push_constant) uniform BloomPrefilter {
  float invDestWidth;
  float invDestHeight;
  uint automaticExposure;
  float exposureScale;
  float threshold;
  float knee;
} pc;

layout(location = 0) out vec4 outColor;

vec3 sceneTap(vec2 uv, vec2 texel, vec2 offset)
{
  return texture(sceneImage, uv + texel * offset).rgb;
}

// The 13 taps as five groups, each weighted by the Karis average of its exposed color
vec3 karisDownsample13(vec2 uv, vec2 texel, float scale)
{
  vec3 a = sceneTap(uv, texel, vec2(-2.0, 2.0));
  vec3 b = sceneTap(uv, texel, vec2(0.0, 2.0));
  vec3 c = sceneTap(uv, texel, vec2(2.0, 2.0));
  vec3 d = sceneTap(uv, texel, vec2(-2.0, 0.0));
  vec3 e = sceneTap(uv, texel, vec2(0.0, 0.0));
  vec3 f = sceneTap(uv, texel, vec2(2.0, 0.0));
  vec3 g = sceneTap(uv, texel, vec2(-2.0, -2.0));
  vec3 h = sceneTap(uv, texel, vec2(0.0, -2.0));
  vec3 i = sceneTap(uv, texel, vec2(2.0, -2.0));
  vec3 j = sceneTap(uv, texel, vec2(-1.0, 1.0));
  vec3 k = sceneTap(uv, texel, vec2(1.0, 1.0));
  vec3 l = sceneTap(uv, texel, vec2(-1.0, -1.0));
  vec3 m = sceneTap(uv, texel, vec2(1.0, -1.0));

  vec3 center = (j + k + l + m) * (0.25 * scale);
  vec3 topLeft = (a + b + d + e) * (0.25 * scale);
  vec3 topRight = (b + c + e + f) * (0.25 * scale);
  vec3 bottomLeft = (d + e + g + h) * (0.25 * scale);
  vec3 bottomRight = (e + f + h + i) * (0.25 * scale);

  float wCenter = BLOOM_CENTER_WEIGHT * bloomKarisWeight(bloomLuma(center));
  float wTopLeft = BLOOM_CORNER_WEIGHT * bloomKarisWeight(bloomLuma(topLeft));
  float wTopRight = BLOOM_CORNER_WEIGHT * bloomKarisWeight(bloomLuma(topRight));
  float wBottomLeft = BLOOM_CORNER_WEIGHT * bloomKarisWeight(bloomLuma(bottomLeft));
  float wBottomRight = BLOOM_CORNER_WEIGHT * bloomKarisWeight(bloomLuma(bottomRight));

  vec3 sum = center * wCenter + topLeft * wTopLeft + topRight * wTopRight + bottomLeft * wBottomLeft
    + bottomRight * wBottomRight;

  return sum / max(wCenter + wTopLeft + wTopRight + wBottomLeft + wBottomRight, BLOOM_EPSILON);
}

void main()
{
  vec2 uv = gl_FragCoord.xy * vec2(pc.invDestWidth, pc.invDestHeight);
  vec2 texel = 1.0 / vec2(textureSize(sceneImage, 0));

  // Uniform across the draw, so the branch costs no divergence
  float scale = pc.automaticExposure != 0u ? exposure.scale : pc.exposureScale;

  vec3 color = bloomSanitize(karisDownsample13(uv, texel, scale));
  float brightness = max(color.r, max(color.g, color.b));

  outColor = vec4(color * bloomThresholdWeight(brightness, pc.threshold, pc.knee), 0.0);
}
