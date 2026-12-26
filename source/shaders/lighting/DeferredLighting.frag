#version 450
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_nonuniform_qualifier : require
#extension GL_EXT_texture_shadow_lod : require
#extension GL_EXT_control_flow_attributes : require

// The deferred lighting pass: a full screen triangle in the scene pass that lights each pixel the G-buffer marks once,
// and writes its depth, so that what is drawn forward afterwards is hidden where it should be. The G-buffer holds its
// surfaces also where something drawn forward lies in front of them, so the samples such a thing leaves uncovered show
// the surface behind. Unmarked pixels are left as they are.
#define VKE_LIGHTING_SET 1
#define VKE_LIGHTS_NO_FRAG_COORD
#include "../common/SceneLighting.glsl"
#include "../common/LightWalk.glsl"
#include "../common/SurfaceLighting.glsl"
#include "../common/GBufferNormal.glsl"
#include "../common/DeferredPosition.glsl"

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

void main()
{
  const ivec2 pixel = ivec2(gl_FragCoord.xy);
  const vec4 color = texelFetch(colorImage, pixel, 0);

  // The alpha marks the pixels that hold a surface to light
  if (color.a < 0.5)
  {
    discard;
  }

  const float depth = texelFetch(depthImage, pixel, 0).x;
  const vec3 specColor = texelFetch(specularImage, pixel, 0).rgb;
  const vec3 normal = decodeNormal(texelFetch(normalImage, pixel, 0).xy);
  const vec3 position = deferredPosition(vec2(pixel) + 0.5, depth, pc.toWorld, pc.depthAndScale);

  outColor = vec4(surfaceLighting(position, uvec2(pixel), color.rgb, specColor, normal, normal), 1.0);
  gl_FragDepth = depth;
}
