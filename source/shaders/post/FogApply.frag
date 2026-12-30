#version 450
#extension GL_GOOGLE_include_directive : require
#include "FogSample.glsl"

// The in-scatter (rgb) and transmittance (a), which the blend composes as inScatter + scene * transmittance
layout(location = 0) out vec4 outColor;

// The distance from the eye to what the pixel shows; the volume's far end for the sky
float viewDistance(ivec2 pixel, vec2 uv)
{
  float depth = texelFetch(depthImage, pixel, 0).r;

  if (depth >= 1.0)
  {
    return fog.range.y;
  }

  return fogDepthDistance(uv, depth);
}

// A value in [0, 1) that varies from pixel to pixel, and with the frame in fog.range.z
float ditherNoise(ivec2 pixel)
{
  vec2 coord = vec2(pixel) + 5.588238 * fog.range.z;

  return fract(52.9829189 * fract(dot(coord, vec2(0.06711056, 0.00583715))));
}

void main()
{
  ivec2 pixel = ivec2(gl_FragCoord.xy);
  vec2 uv = gl_FragCoord.xy / vec2(textureSize(depthImage, 0));
  float slice = fogDistanceSlice(viewDistance(pixel, uv)) + (ditherNoise(pixel) - 0.5) * FOG_DITHER_SLICES;
  vec4 path = fogPathTo(uv, clamp(slice, 0.0, fog.range.w));

  outColor = vec4(path.rgb, path.a);
}
