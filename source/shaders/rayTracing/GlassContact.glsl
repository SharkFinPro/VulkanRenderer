#ifndef VKE_GLASS_CONTACT_GLSL
#define VKE_GLASS_CONTACT_GLSL

// The includer declares the acceleration structure tlas, includes Refraction.glsl and RayRecursion.glsl, and enables
// GL_EXT_ray_query.

// Whether a surface touches the glass where the ray leaves it. The two are in one plane, so which of them the ray hit
// is down to rounding: this lets the ray find the other surface either way. Foliage, the only geometry that is not
// opaque, does not count.
bool isTouched(int depth, vec3 position, vec3 direction, uint cullMask)
{
  if (!canTraceFrom(depth))
  {
    return false;
  }

  rayQueryEXT query;
  rayQueryInitializeEXT(query, tlas,
                        gl_RayFlagsTerminateOnFirstHitEXT | gl_RayFlagsCullBackFacingTrianglesEXT |
                         gl_RayFlagsCullNoOpaqueEXT,
                        cullMask, position - direction * glassRayOffset, 0.0, direction, 2.0 * glassRayOffset);

  while (rayQueryProceedEXT(query))
  {
  }

  return rayQueryGetIntersectionTypeEXT(query, true) != gl_RayQueryCommittedIntersectionNoneEXT;
}

#endif
