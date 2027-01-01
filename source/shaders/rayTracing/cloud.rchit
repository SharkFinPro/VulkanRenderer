#version 460
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_ray_tracing : require
#extension GL_EXT_ray_flags_primitive_culling : require
#include "../common/Sky.glsl"
#include "../common/SceneColor.glsl"
#include "RayPayload.glsl"
#include "RayRecursion.glsl"
#include "CloudDensity.glsl"
#include "CloudMarch.glsl"

layout(primitive_culling);

layout(binding = 0, set = 0) uniform accelerationStructureEXT tlas;

layout(binding = 2, set = 0) uniform RayTracingCamera {
  mat4 viewInverse;
  mat4 projInverse;
  mat4 projection;
  vec3 position;
  float nearPlane;
  float farPlane;
  uint cullMask;
} rtCamera;

layout(location = 0) rayPayloadInEXT RayPayload payload;

// Where this ray was traced to: the far plane for a camera ray (object.rgen), and the length every hit shader gives its
// rays otherwise. gl_RayTmaxEXT is the hit's own distance here, and in the intersection shader that of the nearest
// surface found so far, which depends on the traversal order.
float rayEnd()
{
  return payload.depth == 1
         ? rtCamera.farPlane / dot(gl_WorldRayDirectionEXT, -rtCamera.viewInverse[2].xyz)
         : 10000.0;
}

// What this ray sees without the cloud; payload.hitDistance is left at the surface it found, -1 where there is none
vec3 traceBehindCloud(const float end)
{
  const int currentDepth = payload.depth;

  payload.hitDistance = -1.0;

  if (!canTraceFrom(currentDepth))
  {
    return skyColor(gl_WorldRayDirectionEXT);
  }

  payload.depth = currentDepth + 1;
  // Clouds are the only procedural (AABB) geometry in the TLAS, so skipping AABBs skips this one, also from inside it
  // With the flags of the ray that hit it: inside glass it must keep seeing back faces to find its way out
  traceRayEXT(
    tlas,
    gl_IncomingRayFlagsEXT | gl_RayFlagsSkipAABBEXT,
    payload.cullMask,
    0,
    0,
    0,
    gl_WorldRayOriginEXT,
    gl_RayTminEXT, // Nothing is nearer than the cloud, and a surface on the face of its box is not skipped
    gl_WorldRayDirectionEXT,
    end,
    0
  );
  payload.depth = currentDepth;

  return payload.color;
}

// Blends the cloud between from and to over color. part is the stretch of the box the opacity is averaged over.
vec3 blendCloud(const vec3 color, const vec2 part, const float from, const float to, const float fade)
{
  const float density = cloudOpticalDensity(gl_ObjectRayOriginEXT, gl_ObjectRayDirectionEXT, part, from, to,
                                            cloudStepCount(part.y - part.x));

  return mixAsDisplayed(color, sceneColor(vec3(cloudBrightness(density))), cloudAlpha(density) * fade);
}

void main()
{
  const float rayLength = rayEnd();
  const vec2 box = cloudBoxInterval(gl_ObjectRayOriginEXT, gl_ObjectRayDirectionEXT);

  vec3 color = traceBehindCloud(rayLength);
  const bool blocked = payload.hitDistance >= 0.0;

  // A cloud reaches past the far plane. That part is averaged by itself, so it does not thin the part before it.
  if (!blocked && box.y > rayLength)
  {
    color = blendCloud(color, vec2(rayLength, box.y), rayLength, box.y, 1.0);
  }

  const vec2 part = vec2(box.x, min(box.y, rayLength));

  // The cloud ends at the nearest surface inside its box
  const float end = blocked ? min(part.y, payload.hitDistance) : part.y;

  const float maxDist = 10000.0;
  const float dNorm = clamp(gl_HitTEXT / maxDist, 0.0, 1.0);
  const float horizonFade = pow(1.0 - dNorm, 6.0);

  payload.color = blendCloud(color, part, gl_HitTEXT, end, horizonFade);
}
