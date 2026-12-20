#ifndef VKE_VELOCITY_GLSL
#define VKE_VELOCITY_GLSL

// The velocity buffer's convention, mirrored by renderingManager/Velocity.h (headless test velocity reads this file).
//
// A pixel's velocity is its UV now minus its UV in the previous frame, from the unjittered current and previous
// view-projections: it points from where the surface was to where it is, in UV units (one pixel is 1 / extent).
// UV is clip xy / w * 0.5 + 0.5, the origin at the top left like texture coordinates. Pixels no opaque geometry covers
// keep the cleared value 0 with depth 1; a consumer gets their camera-only motion from cameraVelocity.

// A clip position at or behind the camera plane has no UV; a pixel with such a current or previous position gets no
// motion
const float VELOCITY_MIN_CLIP_W = 1e-6;

// The most a velocity component can be, in UV units: a previous position just in front of the camera plane lands
// arbitrarily far away, which the half float velocity image cannot hold
const float VELOCITY_MAX_UV = 2.0;

vec2 clipToUv(vec4 clip)
{
  return clip.xy / clip.w * 0.5 + 0.5;
}

vec2 velocityFromClip(vec4 current, vec4 previous)
{
  if (!(previous.w > VELOCITY_MIN_CLIP_W) || !(current.w > VELOCITY_MIN_CLIP_W))
  {
    return vec2(0.0);
  }

  return clamp(clipToUv(current) - clipToUv(previous), vec2(-VELOCITY_MAX_UV), vec2(VELOCITY_MAX_UV));
}

// The motion of a pixel at uv and depth that moves with the world: its world position reprojected with the previous
// view-projection
vec2 cameraVelocity(vec2 uv, float depth, mat4 inverseViewProjection, mat4 previousViewProjection)
{
  const vec4 clip = vec4(uv * 2.0 - 1.0, depth, 1.0);
  const vec4 world = inverseViewProjection * clip;

  if (!(abs(world.w) > VELOCITY_MIN_CLIP_W))
  {
    return vec2(0.0);
  }

  return velocityFromClip(clip, previousViewProjection * vec4(world.xyz / world.w, 1.0));
}

#endif
