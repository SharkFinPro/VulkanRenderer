#ifndef VKE_GLASS_CONTACT_GLSL
#define VKE_GLASS_CONTACT_GLSL

// The includer declares the acceleration structure tlas, includes Refraction.glsl, RayRecursion.glsl, HitGeometry.glsl
// and HitShading.glsl, and enables GL_EXT_ray_query.

// Whether a surface touches the glass where the ray leaves it. The two are in one plane, so which of them the ray hit
// is down to rounding: this lets the ray find the other surface either way. Foliage does not count, and a cut-out
// object counts where it is not clear.
bool isTouched(int depth, vec3 position, vec3 direction, uint cullMask)
{
  if (!canTraceFrom(depth))
  {
    return false;
  }

  rayQueryEXT query;
  rayQueryInitializeEXT(query, tlas,
                        gl_RayFlagsTerminateOnFirstHitEXT | gl_RayFlagsCullBackFacingTrianglesEXT |
                         (hasAlphaCutouts ? gl_RayFlagsNoneEXT : gl_RayFlagsCullNoOpaqueEXT),
                        cullMask, position - direction * glassRayOffset, 0.0, direction, 2.0 * glassRayOffset);

  while (rayQueryProceedEXT(query))
  {
    // The cloud's box is a candidate too, of another kind
    if (hasAlphaCutouts &&
        rayQueryGetIntersectionTypeEXT(query, false) == gl_RayQueryCandidateIntersectionTriangleEXT &&
        rayQueryGetIntersectionInstanceShaderBindingTableRecordOffsetEXT(query, false) == 0u &&
        VKE_CANDIDATE_PASSES_CUTOUT(query, direction, tracedConeWidth))
    {
      rayQueryConfirmIntersectionEXT(query);
    }
  }

  return rayQueryGetIntersectionTypeEXT(query, true) != gl_RayQueryCommittedIntersectionNoneEXT;
}

#endif
