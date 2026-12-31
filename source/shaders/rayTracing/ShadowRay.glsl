#ifndef VKE_SHADOW_RAY_GLSL
#define VKE_SHADOW_RAY_GLSL

// The shadow tests of traced light, as ray queries, shared by the traced surface lighting (HitShading.glsl) and the
// traced fog (../post/FogInjectTraced.comp). Before the include, the includer declares the acceleration structure tlas
// and hasAlphaCutouts, whether a traced object may be cut out, includes RayRecursion.glsl and HitGeometry.glsl, and
// enables GL_EXT_ray_query. cullMask is the light's (shadowCullMaskOf): an instance has its bit when it casts traced
// shadows and shadows that light.

// The ray cone's width at the surface being shaded, which the alpha of a cut-out caster is filtered to
float tracedConeWidth = 0.0;

// Whether anything with the light's instance mask bit lies along the ray, as an inline ray
// query rather than a traced ray: no miss shader or payload, and no call, so the values this shader keeps across a
// shadow test stay in registers instead of being saved to and restored from local memory around it. The instances with
// that bit are opaque but for cut-out objects (foliage casts no traced shadow), so without those the query forces
// opaque and has no candidates to resolve. Past the recursion limit no solid shadows anything, as for a traced shadow
// ray.
bool isOccludedRay(int depth, uint cullMask, vec3 origin, vec3 direction, float tMax)
{
  if (!canTraceFrom(depth))
  {
    return false;
  }

  rayQueryEXT query;
  rayQueryInitializeEXT(query, tlas,
                        gl_RayFlagsTerminateOnFirstHitEXT |
                          (hasAlphaCutouts ? gl_RayFlagsNoneEXT : gl_RayFlagsOpaqueEXT),
                        cullMask, origin, 0.001, direction, tMax);

  while (rayQueryProceedEXT(query))
  {
    if (hasAlphaCutouts && VKE_CANDIDATE_PASSES_CUTOUT(query, direction, tracedConeWidth))
    {
      rayQueryConfirmIntersectionEXT(query);
    }
  }

  return rayQueryGetIntersectionTypeEXT(query, true) != gl_RayQueryCommittedIntersectionNoneEXT;
}

// A directional light has no position: the ray along the light vector has no end
bool isOccludedAlongDirection(int depth, uint cullMask, vec3 fragPos, vec3 toLight)
{
  return isOccludedRay(depth, cullMask, fragPos, toLight, 1.0e30);
}

// A positional light: L is the unit vector from the fragment toward the light, lightDist the distance to it. The ray
// starts and ends 0.001 short of both, so a light closer than that leaves no valid interval to query and is unoccluded.
bool isOccluded(int depth, uint cullMask, vec3 fragPos, vec3 L, float lightDist)
{
  return lightDist > 0.002 && isOccludedRay(depth, cullMask, fragPos, L, lightDist - 0.001);
}

#endif
