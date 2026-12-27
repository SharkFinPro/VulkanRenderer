#version 460
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_ray_tracing : require
#extension GL_EXT_ray_query : require
#extension GL_EXT_control_flow_attributes : require
#extension GL_KHR_shader_subgroup_arithmetic : require
#extension GL_EXT_scalar_block_layout : require
#extension GL_EXT_nonuniform_qualifier  : require
#extension GL_EXT_buffer_reference : require
#extension GL_EXT_buffer_reference_uvec2 : require
#include "../common/Lighting.glsl"
#include "../common/Sky.glsl"
#include "InstanceMasks.glsl"
#include "RayCone.glsl"
#include "RayPayload.glsl"
#include "RayRecursion.glsl"
#include "Refraction.glsl"
#include "CloudDensity.glsl"
#include "CloudMarch.glsl"
#include "CloudShadow.glsl"
#include "HitGeometry.glsl"

layout(binding = 0, set = 0) uniform accelerationStructureEXT tlas;

layout(location = 0) rayPayloadInEXT RayPayload payload;

hitAttributeEXT vec2 barycentrics;

#include "HitShading.glsl"

// What the hierarchy's lights of one type add. Each invocation walks the tree on its own, and shades its next light
// once no other invocation of the subgroup has one earlier in the walk, so nearby hits trace their shadow rays toward
// the same light together, as the loops over the cull masks do. Whichever invocations of the subgroup are here,
// each is given all of its own lights.
vec3 shadeHierarchyLights(bool spot, Surface surface)
{
  vec3 result = vec3(0);
  LightTypeWalk walk = startHitLights(spot);
  int i = nextHitLight(walk, surface.position);

  for (uint first = subgroupMin(walk.place); first != 0xFFFFFFFFu; first = subgroupMin(walk.place))
  {
    if (walk.place == first)
    {
      result += spot ? shadeSpotLight(i, surface) : shadePointLight(i, surface);
      i = nextHitLight(walk, surface.position);
    }
  }

  return result;
}

// Whether a surface touches the glass where the ray leaves it. The two are in one plane, so which of them the ray hit is
// down to rounding: this lets the ray find the other surface either way. Foliage, the only geometry that is not opaque,
// does not count.
bool isTouched(int depth, vec3 position)
{
  if (!canTraceFrom(depth))
  {
    return false;
  }

  rayQueryEXT query;
  rayQueryInitializeEXT(query, tlas,
                        gl_RayFlagsTerminateOnFirstHitEXT | gl_RayFlagsCullBackFacingTrianglesEXT | gl_RayFlagsCullNoOpaqueEXT,
                        payload.cullMask, position - gl_WorldRayDirectionEXT * glassRayOffset, 0.0,
                        gl_WorldRayDirectionEXT, 2.0 * glassRayOffset);

  while (rayQueryProceedEXT(query))
  {
  }

  return rayQueryGetIntersectionTypeEXT(query, true) != gl_RayQueryCommittedIntersectionNoneEXT;
}

// Traces on from a glass surface into payload.color; the sky stands in past the recursion limit. coneWidth is the ray
// cone's width at the surface.
void traceThroughGlass(int depth, vec3 position, float coneWidth, Bend bend)
{
  if (!canTraceFrom(depth))
  {
    payload.color = skyColor(bend.direction);
    return;
  }

  payload.depth = depth + 1;
  payload.coneWidth = coneWidth;
  traceRayEXT(
    tlas,
    bend.insideGlass ? gl_RayFlagsNoneEXT : gl_RayFlagsCullBackFacingTrianglesEXT,
    payload.cullMask,
    0,
    0,
    0,
    glassRayOrigin(position, gl_WorldRayDirectionEXT, bend),
    0.0,
    bend.direction,
    10000.0,
    0
  );
}

void main()
{
  // The level this hit runs at, read before any trace below changes the payload
  const int depth = payload.depth;
  // The cone's width at the hit, also read now: it is the width where the secondary rays start
  const float hitWidth = coneWidthAt(payload.coneWidth, payload.coneSpread, gl_HitTEXT);

  MeshInfo info = meshInfos[gl_InstanceCustomIndexEXT];

  // The lights that reach the hit, found while the load above is in flight. The hit point from the ray is only for
  // this cull; the shading below uses the interpolated position and drops a light that does not reach it.
  const bool culled = lightsFitCullEntries();
  const vec3 cullPos = gl_WorldRayOriginEXT + gl_WorldRayDirectionEXT * gl_HitTEXT;
  const uvec2 pointMask = culled ? pointLightsInRange(cullPos) : uvec2(0u);
  const uvec2 spotMask = culled ? spotLightsInRange(cullPos) : uvec2(0u);

  const HitAttributes hit = hitAttributes(info, gl_PrimitiveID, barycentrics, gl_ObjectToWorldEXT,
                                          gl_WorldToObjectEXT, gl_WorldRayDirectionEXT, hitWidth);
  const vec3 fragPos = hit.position;
  vec3 fragNormal = hit.normal;

  // Only a ray inside glass hits a back face, every other ray culls them
  if (gl_HitKindEXT == gl_HitKindBackFacingTriangleEXT)
  {
    fragNormal = -fragNormal;

    // Where the ray leaves the glass it only transmits: no lights, reflection or blend
    if (info.refractivity > 0.0)
    {
      const Bend bend = isTouched(depth, fragPos)
                        ? Bend(gl_WorldRayDirectionEXT, false)
                        : bendAtSurface(gl_WorldRayDirectionEXT, fragNormal, info.indexOfRefraction, false);
      traceThroughGlass(depth, fragPos, hitWidth, bend);

      payload.depth = depth;
      payload.hitDistance = gl_HitTEXT;
      return;
    }
  }

  const Surface surface = Surface(depth, fragPos, fragNormal, hit.color, hit.specular, gl_WorldRayOriginEXT, fragPos);

  vec3 result = vec3(0);
  if (culled)
  {
    result = shadeCulledLights(surface, pointMask, spotMask);
  }
  else
  {
    result = shadeHierarchyLights(false, surface);
    result += shadeHierarchyLights(true, surface);
  }

  result = shadeDirectionalLights(result, surface);

  if (info.reflectivity > 0.0 && canTraceFrom(depth))
  {
    vec3 reflectDir = reflect(gl_WorldRayDirectionEXT, fragNormal);

    payload.depth = depth + 1;
    payload.coneWidth = hitWidth;
    traceRayEXT(
      tlas,
      gl_RayFlagsCullBackFacingTrianglesEXT,
      payload.cullMask,
      0,
      0,
      0,
      fragPos,
      0.1,
      reflectDir,
      10000.0,
      0
    );

    result = mix(result, payload.color, info.reflectivity);
  }

  if (info.refractivity > 0.0)
  {
    traceThroughGlass(depth, fragPos, hitWidth,
                      bendAtSurface(gl_WorldRayDirectionEXT, fragNormal, info.indexOfRefraction, true));

    result = mix(result, payload.color, info.refractivity);
  }

  payload.color = result;
  payload.depth = depth;
  payload.hitDistance = gl_HitTEXT;
}