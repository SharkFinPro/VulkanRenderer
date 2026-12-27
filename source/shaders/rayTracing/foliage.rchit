#version 460
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_ray_tracing : require
#extension GL_EXT_buffer_reference : require
#extension GL_EXT_nonuniform_qualifier : require
#extension GL_EXT_buffer_reference_uvec2 : require
// Hits can lie outside the view, which the light tiles do not cover
#define VKE_LIGHTS_RAY_HIT
#include "../foliage/FoliageShading.glsl"
#include "FoliageHit.glsl"
#include "RayPayload.glsl"
#include "RayRecursion.glsl"

layout(binding = 0, set = 0) uniform accelerationStructureEXT tlas;

layout(location = 0) rayPayloadInEXT RayPayload payload;

hitAttributeEXT vec2 barycentrics;

// Lit as Foliage.frag lights the rasterized foliage, and blended over what the ray sees past it as raster blends it over
// what was drawn behind it: alpha to coverage keeps a fraction alpha of the samples and each blends by alpha, so the
// leaf's opacity there is alpha squared
void main()
{
  // Read before the trace below, whose hit shaders write the payload
  const float coneWidth = payload.coneWidth;
  const FoliageSurface surface = foliageSurface(gl_GeometryIndexEXT, gl_PrimitiveID, barycentrics,
                                                 gl_WorldRayDirectionEXT,
                                                 coneWidthAt(coneWidth, payload.coneSpread, gl_HitTEXT));

  vec3 result = foliageLighting(surface.color.rgb, surface.position);

  const int currentDepth = payload.depth;

  const float opacity = surface.color.a * surface.color.a;

  if (opacity < 1.0 && canTraceFrom(currentDepth))
  {
    payload.depth = currentDepth + 1;
    payload.coneWidth = coneWidthAt(coneWidth, payload.coneSpread, gl_HitTEXT + 0.001);
    // With the flags of the ray that hit the leaf: inside glass it must keep seeing back faces to find its way out
    traceRayEXT(
      tlas,
      gl_IncomingRayFlagsEXT,
      payload.cullMask,
      0,
      0,
      0,
      gl_WorldRayOriginEXT + gl_WorldRayDirectionEXT * (gl_HitTEXT + 0.001),
      0.001,
      gl_WorldRayDirectionEXT,
      10000.0,
      0
    );

    result = mix(payload.color, result, opacity);
  }

  payload.color = result;
  payload.depth = currentDepth;
  // Raster writes the leaf's depth for every texel it draws, blended or not
  payload.hitDistance = gl_HitTEXT;
}
