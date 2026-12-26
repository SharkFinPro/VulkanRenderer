// The world position of a G-buffer pixel, from its depth value and the push block of lighting/DeferredLighting.frag
// (DeferredLightingPush in renderingManager/Deferred.h). Written in the subset GLSL and GLM share (no swizzles, inout,
// layout or resources), so the deferred check compiles this file as C++.
#ifndef VKE_DEFERRED_POSITION_GLSL
#define VKE_DEFERRED_POSITION_GLSL

// The distance in front of the camera of a depth value: depth = -[2][2] + [3][2] / d, so d = [3][2] / (depth + [2][2]).
// The sum is exact in float for the depths past twice the near plane, and only the depth's own rounding remains, which
// grows with d * d / near.
float deferredViewDepth(float depth, float depthScale, float depthOffset)
{
  return depthOffset / (depth + depthScale);
}

// pixel is in pixels, at the pixel's center; depthAndScale is the push block's
vec3 deferredPosition(vec2 pixel, float depth, mat4 toWorld, vec4 depthAndScale)
{
  float viewDepth = deferredViewDepth(depth, depthAndScale.x, depthAndScale.y);
  float x = pixel.x * depthAndScale.z - 1.0f;
  float y = pixel.y * depthAndScale.w - 1.0f;

  return vec3(toWorld * vec4(x * viewDepth, y * viewDepth, viewDepth, 1.0f));
}

#endif
