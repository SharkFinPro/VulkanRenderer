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

// The pipeline is built once, so its ray queries always allow for cut-out casters
const bool hasAlphaCutouts = true;

#include "HitShading.glsl"
#include "GlassContact.glsl"

// Traces on from a glass surface into payload.color; the sky stands in past the recursion limit. coneWidth is the ray
// cone's width at the surface. sheet says the surface is a two-sided object's (passSheet).
void traceThroughGlass(int depth, vec3 position, float coneWidth, Bend bend, bool sheet)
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
    sheet ? sheetRayOrigin(position, bend.direction) :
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

  tracedConeWidth = hitWidth;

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
  const bool sheet = (info.flags & meshTwoSidedFlag) != 0u;

  // Only a ray inside glass or one that meets a two-sided object hits a back face, every other ray culls them
  if (gl_HitKindEXT == gl_HitKindBackFacingTriangleEXT)
  {
    fragNormal = -fragNormal;

    // Where the ray leaves the glass it only transmits: no lights, reflection or blend. A sheet's back is a surface
    // like its front.
    if (!sheet && info.refractivity > 0.0)
    {
      const Bend bend = isTouched(depth, fragPos, gl_WorldRayDirectionEXT, payload.cullMask)
                        ? Bend(gl_WorldRayDirectionEXT, false)
                        : bendAtSurface(gl_WorldRayDirectionEXT, fragNormal, info.indexOfRefraction, false);
      traceThroughGlass(depth, fragPos, hitWidth, bend, false);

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
    const bool insideGlass = (gl_IncomingRayFlagsEXT & gl_RayFlagsCullBackFacingTrianglesEXT) == 0u;
    traceThroughGlass(depth, fragPos, hitWidth,
                      sheet ? passSheet(gl_WorldRayDirectionEXT, insideGlass)
                            : bendAtSurface(gl_WorldRayDirectionEXT, fragNormal, info.indexOfRefraction, true),
                      sheet);

    result = mix(result, payload.color, info.refractivity);
  }

  payload.color = result;
  payload.depth = depth;
  payload.hitDistance = gl_HitTEXT;
}