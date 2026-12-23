#version 450
#extension GL_GOOGLE_include_directive : require
#include "Fog.glsl"

layout(set = 0, binding = 3) uniform sampler3D integratedVolume;
layout(set = 0, binding = 4) uniform sampler2D depthImage;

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

  vec4 position = fog.inverseProjection * vec4(uv * 2.0 - 1.0, depth, 1.0);

  return length(position.xyz / position.w);
}

// A value in [0, 1) that varies from pixel to pixel, and with the frame in fog.range.z
float ditherNoise(ivec2 pixel)
{
  vec2 coord = vec2(pixel) + 5.588238 * fog.range.z;

  return fract(52.9829189 * fract(dot(coord, vec2(0.06711056, 0.00583715))));
}

// The in-scatter (rgb) and transmittance (a) of the path to a slice coordinate
vec4 pathTo(vec2 uv, float slice)
{
  vec4 path = textureLod(integratedVolume, vec3(uv, fogSampleCoordinate(slice)), 0.0);

  // The first texel ends one slice out, and the path to the start of the volume is empty
  return mix(vec4(0.0, 0.0, 0.0, 1.0), path, min(slice, 1.0));
}

void main()
{
  ivec2 pixel = ivec2(gl_FragCoord.xy);
  vec2 uv = gl_FragCoord.xy / vec2(textureSize(depthImage, 0));
  float slice = fogDistanceSlice(viewDistance(pixel, uv)) + (ditherNoise(pixel) - 0.5) * FOG_DITHER_SLICES;
  vec4 path = pathTo(uv, clamp(slice, 0.0, FOG_SLICES));

  outColor = vec4(path.rgb, path.a);
}
