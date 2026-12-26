#version 450
#extension GL_GOOGLE_include_directive : require

// The light tile debug views, replacing the tonemap as the post chain's final pass: the scene, clamped, under a heat
// map of a light count. Without pc.walked it is the lights of the pixel's tile (its mask's bits and the lights with no
// range); with it, the lights a fragment there would walk (those bits within its depth bin, and the lights with no
// range), and pixels the depth prepass left empty show the scene alone. Blue is 1 light, through green and yellow to
// red at pc.fullScaleLights, and white above it; 0 lights leave the scene as it is.
#include "Tonemap.glsl"
#define VKE_LIGHT_TILE_SET 2
#include "../common/LightTiles.glsl"

layout(set = 0, binding = 0) uniform sampler2D sceneImage;
layout(set = 1, binding = 1) uniform sampler2D depthImage;

// Mirrors LightTileDebugPush in lights/LightTiles.h
layout(push_constant) uniform LightTileDebug {
  uint base; // Of the view's words
  uint walked;
  float fullScaleLights;
  float depthScale; // The projection's [2][2] and [3][2], which turn a depth buffer value into a view depth
  float depthOffset;
} pc;

layout(location = 0) out vec4 outColor;

const float heatOpacity = 0.6;

vec3 heat(float count)
{
  if (count > pc.fullScaleLights)
  {
    return vec3(1.0);
  }

  const float t = clamp((count - 1.0) / max(pc.fullScaleLights - 1.0, 1.0), 0.0, 1.0);

  return clamp(vec3(3.0 * t - 1.0, min(3.0 * t, 3.0 - 3.0 * t), 1.0 - 3.0 * t), 0.0, 1.0);
}

uint tileCount(uvec2 pixel)
{
  const uint mask = lightTileMask(pc.base, pixel);
  uint count = 0u;

  for (uint word = 0u; word < lightTiles[pc.base + lightTileWords]; ++word)
  {
    count += uint(bitCount(lightTiles[mask + word]));
  }

  return count;
}

uint walkedCount(uvec2 pixel, float depth)
{
  const uint mask = lightTileMask(pc.base, pixel);
  const uint bin = lightDepthBin(pc.base, depth);
  uint count = 0u;

  for (uint type = 0u; type < 2u; ++type)
  {
    const uvec2 range = lightBinRange(pc.base, bin, type == 1u);

    for (uint word = range.x / 32u; range.x <= range.y && word <= range.y / 32u; ++word)
    {
      count += uint(bitCount(lightMaskBits(mask, word, range)));
    }
  }

  return count;
}

void main()
{
  const ivec2 texel = ivec2(gl_FragCoord.xy);
  const vec3 scene = tonemapToDisplay(0u, texelFetch(sceneImage, texel, 0)).rgb;
  const float deviceDepth = texelFetch(depthImage, texel, 0).x;

  if (pc.walked != 0u && deviceDepth >= 1.0)
  {
    outColor = vec4(scene, 1.0);
    return;
  }

  const uint rangeless = lightTiles[pc.base + lightRangelessPointCount] + lightTiles[pc.base + lightRangelessSpotCount];
  const uint count = rangeless + (pc.walked != 0u
    ? walkedCount(uvec2(texel), pc.depthOffset / (deviceDepth + pc.depthScale))
    : tileCount(uvec2(texel)));

  outColor = vec4(count == 0u ? scene : mix(scene, heat(float(count)), heatOpacity), 1.0);
}
