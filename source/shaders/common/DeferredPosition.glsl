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

// Where the shadow rays of a G-buffer pixel start, or its surface shadows itself. The depth value's rounding moves the
// position along the view ray by about d^2 / near / 2^25, and the position's own by a few millionths of the distance:
// the origin steps back twice that. The rasterizer's depth is off by more than its rounding on large triangles, so the
// origin also lifts four times as far off the surface along the normal, but never more than pixelSize, a pixel's height
// at the position. ray is the unit view ray to the position.
vec3 deferredShadowOrigin(vec3 position, vec3 normal, vec3 ray, float viewDepth, float nearPlane,
                          float depthPerUnitDistance, float pixelSize)
{
  float error = viewDepth * viewDepth / nearPlane * (1.0f / 16777216.0f) + viewDepth * 1.0e-6f;

  return position - ray * (error / depthPerUnitDistance) + normal * min(4.0f * error, pixelSize);
}

#endif
