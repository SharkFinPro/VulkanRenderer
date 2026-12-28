// Reading a view's integrated fog volume: by FogApply.frag for what the opaque passes drew, and by the fogged variants of
// the draws that blend over it, each at its own fragment's depth. FOG_SET is the index of the fog set.
#include "Fog.glsl"

layout(set = FOG_SET, binding = 3) uniform sampler3D integratedVolume;
layout(set = FOG_SET, binding = 4) uniform sampler2D depthImage;

// The distance from the eye to the point at a depth buffer value
float fogDepthDistance(vec2 uv, float depth)
{
  vec4 position = fog.inverseProjection * vec4(uv * 2.0 - 1.0, depth, 1.0);

  return length(position.xyz / position.w);
}

// The in-scatter (rgb) and transmittance (a) of the path to a slice coordinate
vec4 fogPathTo(vec2 uv, float slice)
{
  vec4 path = textureLod(integratedVolume, vec3(uv, fogSampleCoordinate(slice)), 0.0);

  // The first texel ends one slice out, and the path to the start of the volume is empty
  return mix(vec4(0.0, 0.0, 0.0, 1.0), path, min(slice, 1.0));
}

// The path to the fragment being shaded, at a depth buffer value. Without dither: the volume filters linearly.
vec4 fogToFragment(float depth)
{
  vec2 uv = gl_FragCoord.xy / vec2(textureSize(depthImage, 0));

  return fogPathTo(uv, fogDistanceSlice(fogDepthDistance(uv, depth)));
}

// A color that is alpha blended over what is behind it, which holds the fog of its own distance
vec3 fogBlendedColor(vec3 color, vec4 path)
{
  return color * path.a + path.rgb;
}

// A color that is added to what is behind it, which holds the in-scatter already
vec3 fogAddedColor(vec3 color, vec4 path)
{
  return color * path.a;
}
