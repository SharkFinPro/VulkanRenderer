#version 450
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_nonuniform_qualifier : require
#extension GL_EXT_texture_shadow_lod : require
#extension GL_EXT_control_flow_attributes : require

// The deferred lighting pass: a full screen triangle in the scene pass that lights each pixel the G-buffer marks once,
// and writes its depth, so that what is drawn forward afterwards is hidden where it should be. A pixel whose center
// geometry drawn forward covers is lit as a neighbor behind it (common/DeferredNeighbor.glsl), for the samples that
// geometry leaves uncovered. Every other pixel is left as it is.
#define VKE_LIGHTING_SET 1
#define VKE_LIGHTS_NO_FRAG_COORD
#include "../common/SceneLighting.glsl"
#include "../common/LightWalk.glsl"
#include "../common/SurfaceLighting.glsl"
#include "../common/GBufferNormal.glsl"
#include "../common/DeferredPosition.glsl"
#include "../common/DeferredNeighbor.glsl"

layout(set = 0, binding = 0) uniform sampler2D colorImage;
layout(set = 0, binding = 1) uniform sampler2D specularImage;
layout(set = 0, binding = 2) uniform sampler2D normalImage;
layout(set = 0, binding = 3) uniform sampler2D depthImage;

// Mirrors DeferredLightingPush in renderingManager/Deferred.h
layout(push_constant) uniform DeferredLighting {
  mat4 toWorld;
  vec4 depthAndScale;
} pc;

layout(location = 0) out vec4 outColor;

// The alpha of the color image marks the pixels whose lighting is deferred
bool isMarked(ivec2 texel)
{
  return texelFetch(colorImage, texel, 0).a > 0.5;
}

// The pixel whose surface this one is lit as: itself when marked, else a marked neighbor behind the geometry here
bool findSurface(ivec2 pixel, out ivec2 source)
{
  source = pixel;

  if (isMarked(pixel))
  {
    return true;
  }

  const float ownDepth = texelFetch(depthImage, pixel, 0).x;

  if (ownDepth >= 1.0)
  {
    return false;
  }

  const ivec2 last = textureSize(depthImage, 0) - 1;
  float depths[deferredNeighborCount];

  for (int i = 0; i < deferredNeighborCount; ++i)
  {
    const ivec2 texel = clamp(pixel + deferredNeighborOffset(i), ivec2(0), last);

    depths[i] = isMarked(texel) ? texelFetch(depthImage, texel, 0).x : 0.0;
  }

  const int neighbor = deferredNeighbor(ownDepth, depths);

  if (neighbor < 0)
  {
    return false;
  }

  source = clamp(pixel + deferredNeighborOffset(neighbor), ivec2(0), last);

  return true;
}

void main()
{
  ivec2 source;

  if (!findSurface(ivec2(gl_FragCoord.xy), source))
  {
    discard;
  }

  const float depth = texelFetch(depthImage, source, 0).x;
  const vec3 albedo = texelFetch(colorImage, source, 0).rgb;
  const vec3 specColor = texelFetch(specularImage, source, 0).rgb;
  const vec3 normal = decodeNormal(texelFetch(normalImage, source, 0).xy);
  // At the source's own pixel center, where its depth was taken, whose light tile holds what reaches it
  const vec3 position = deferredPosition(vec2(source) + 0.5, depth, pc.toWorld, pc.depthAndScale);

  outColor = vec4(surfaceLighting(position, uvec2(source), albedo, specColor, normal, normal), 1.0);
  gl_FragDepth = depth;
}
