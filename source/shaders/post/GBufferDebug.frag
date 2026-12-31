#version 450
#extension GL_GOOGLE_include_directive : require

// The G-buffer debug views, replacing the tonemap as the post chain's final pass: the color or the specular color as
// stored, the normal as 0.5 + 0.5 n, or the depth as distance in front of the camera, log2(1 + d) over that of the far
// plane, so near geometry is dark. A pixel the G-buffer does not mark shows magenta: bright where opaque geometry was
// drawn there by the velocity pass, dark on the background. In the depth view it keeps its shade, tinted magenta.
#include "../common/GBufferNormal.glsl"
#include "../common/SceneColor.glsl"

layout(set = 0, binding = 0) uniform sampler2D colorImage;
layout(set = 0, binding = 1) uniform sampler2D specularImage;
layout(set = 0, binding = 2) uniform sampler2D normalImage;
layout(set = 0, binding = 3) uniform sampler2D depthImage;

// Mirrors GBufferDebugPush in renderingManager/GBuffer.h
layout(push_constant) uniform GBufferDebug {
  uint channel; // Color, specular, normal, depth
  float depthScale; // The projection's [2][2] and [3][2]
  float depthOffset;
  float farPlane;
} pc;

layout(location = 0) out vec4 outColor;

const uint channelColor = 0u;
const uint channelSpecular = 1u;
const uint channelNormal = 2u;
const uint channelDepth = 3u;

float depthShade(float depth)
{
  if (depth >= 1.0)
  {
    return 1.0;
  }

  const float distance = pc.depthOffset / (depth + pc.depthScale);

  return clamp(log2(1.0 + distance) / log2(1.0 + pc.farPlane), 0.0, 1.0);
}

vec3 markedValue(ivec2 texel, vec3 color)
{
  if (pc.channel == channelSpecular)
  {
    return displayColor(texelFetch(specularImage, texel, 0).rgb);
  }

  if (pc.channel == channelNormal)
  {
    return 0.5 + 0.5 * decodeNormal(texelFetch(normalImage, texel, 0).xy);
  }

  return displayColor(color);
}

void main()
{
  const ivec2 texel = ivec2(gl_FragCoord.xy);
  const vec4 color = texelFetch(colorImage, texel, 0);
  const float depth = texelFetch(depthImage, texel, 0).x;
  const bool marked = color.a > 0.5;

  if (pc.channel == channelDepth)
  {
    const float shade = depthShade(depth);
    outColor = vec4(marked ? vec3(shade) : vec3(shade, 0.0, shade), 1.0);
    return;
  }

  const vec3 unmarked = vec3(1.0, 0.0, 1.0) * (depth < 1.0 ? 0.8 : 0.25);

  outColor = vec4(marked ? markedValue(texel, color.rgb) : unmarked, 1.0);
}
