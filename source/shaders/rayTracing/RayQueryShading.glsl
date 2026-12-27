// A ray traced view shaded in one compute shader with ray queries, in place of the ray tracing pipeline: the same light
// as object.rchit (HitShading.glsl) with its reflections followed in a loop. The first surface of a pixel comes from the
// view's G-buffer, or from a ray query of its own when the includer defines VKE_PRIMARY_RAY_QUERY. It shades only what
// renderer3D/RayQueryShading.h lets it: standard objects, no cloud, foliage, volume surface or glass, and no more
// lights than there are cull entries.
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_ray_query : require
#extension GL_EXT_control_flow_attributes : require
#extension GL_KHR_shader_subgroup_arithmetic : require
#extension GL_EXT_scalar_block_layout : require
#extension GL_EXT_nonuniform_qualifier : require
#extension GL_EXT_buffer_reference : require
#extension GL_EXT_buffer_reference_uvec2 : require
#include "../common/Lighting.glsl"
#include "../common/Sky.glsl"
#include "InstanceMasks.glsl"
#include "RayCone.glsl"
#include "RayRecursion.glsl"
#include "HitGeometry.glsl"
#ifndef VKE_PRIMARY_RAY_QUERY
#include "../common/GBufferNormal.glsl"
#include "../common/DeferredPosition.glsl"
#endif

layout(local_size_x = 8, local_size_y = 8) in;

layout(binding = 0, set = 0) uniform accelerationStructureEXT tlas;

layout(binding = 2, set = 0) uniform Camera {
  mat4 viewInverse;
  mat4 projInverse;
  mat4 projection;
  vec3 position;
  float nearPlane;
  float farPlane;
  uint cullMask;
} camera;

layout(binding = 0, set = 2, rgba16f) uniform writeonly image2D outputImage;
layout(binding = 1, set = 2, r32f) uniform writeonly image2D depthImage;

#ifndef VKE_PRIMARY_RAY_QUERY
layout(set = 3, binding = 0) uniform sampler2D gbufferColor;
layout(set = 3, binding = 1) uniform sampler2D gbufferSpecular;
layout(set = 3, binding = 2) uniform sampler2D gbufferNormal;
layout(set = 3, binding = 3) uniform sampler2D gbufferDepth;

// Mirrors DeferredLightingPush in renderingManager/Deferred.h
layout(push_constant) uniform DeferredLighting {
  mat4 toWorld;
  vec4 depthAndScale;
} pc;
#endif

// Views with a cloud take the ray tracing pipeline
float cloudTransmittance(vec3 origin, vec3 toLight, float lightDistance)
{
  return 1.0;
}

#include "HitShading.glsl"

void main()
{
  const ivec2 pixel = ivec2(gl_GlobalInvocationID.xy);
  const ivec2 size = imageSize(outputImage);
  if (any(greaterThanEqual(pixel, size)))
  {
    return;
  }

  // The pixel's ray, as object.rgen builds it
  const vec2 ndc = (vec2(pixel) + vec2(0.5)) / vec2(size) * 2.0 - 1.0;
  const vec3 eye = (camera.viewInverse * vec4(0.0, 0.0, 0.0, 1.0)).xyz;
  const vec4 target = camera.projInverse * vec4(ndc.x, ndc.y, 1.0, 1.0);
  const vec3 viewDirection = normalize(target.xyz / target.w);
  const float depthPerUnitDistance = -viewDirection.z;
  const float coneSpread = raySpread(camera.projection[1][1], float(size.y), depthPerUnitDistance);

  vec3 rayDirection = (camera.viewInverse * vec4(viewDirection, 0.0)).xyz;

  Surface surface;
  surface.viewer = eye;
  float reflectivity = 0.0;
  float coneWidth = 0.0;
  float depth = 1.0;

#ifdef VKE_PRIMARY_RAY_QUERY
  vec3 rayOrigin = eye;
  float tMin = camera.nearPlane / depthPerUnitDistance;
  float tMax = camera.farPlane / depthPerUnitDistance;
  bool traceNext = true;
#else
  vec3 rayOrigin;
  float tMin;
  float tMax;
  bool traceNext = false;

  const vec4 albedo = texelFetch(gbufferColor, pixel, 0);

  // The alpha marks the pixels that hold a surface; the others show the sky
  if (albedo.a < 0.5)
  {
    imageStore(outputImage, pixel, vec4(skyColor(rayDirection), 1.0));
    imageStore(depthImage, pixel, vec4(1.0));
    return;
  }

  {
    depth = texelFetch(gbufferDepth, pixel, 0).x;
    const vec4 specular = texelFetch(gbufferSpecular, pixel, 0);
    const float viewDepth = deferredViewDepth(depth, pc.depthAndScale.x, pc.depthAndScale.y);
    const float hitDistance = viewDepth / depthPerUnitDistance;

    surface.position = deferredPosition(vec2(pixel) + 0.5, depth, pc.toWorld, pc.depthAndScale);
    surface.normal = decodeNormal(texelFetch(gbufferNormal, pixel, 0).xy);
    surface.color = albedo.rgb;
    surface.specular = specular.rgb;

    // The depth value's rounding moves the point along the view ray by about d^2 / near / 2^25, and the position's own
    // by a few millionths of the distance: shadow rays start twice that toward the eye, or the surface shadows itself
    const float error = viewDepth * viewDepth / camera.nearPlane * (1.0 / 16777216.0) + viewDepth * 1.0e-6;
    surface.shadowOrigin = surface.position - rayDirection * (error / depthPerUnitDistance);

    reflectivity = specular.a;
    coneWidth = coneWidthAt(0.0, coneSpread, hitDistance);
  }
#endif

  // Each pass shades one surface and, where it reflects, follows the reflection to the next: what the closest hit
  // shader's recursion does, its mix() unrolled into a sum weighted by what the surfaces before let through
  vec3 color = vec3(0.0);
  float throughput = 1.0;

  for (int level = 1; level <= rayRecursionDepth; level++)
  {
    if (traceNext)
    {
      rayQueryEXT query;
      rayQueryInitializeEXT(query, tlas, gl_RayFlagsCullBackFacingTrianglesEXT | gl_RayFlagsOpaqueEXT,
                            camera.cullMask, rayOrigin, tMin, rayDirection, tMax);

      while (rayQueryProceedEXT(query))
      {
      }

      if (rayQueryGetIntersectionTypeEXT(query, true) == gl_RayQueryCommittedIntersectionNoneEXT)
      {
        color += throughput * skyColor(rayDirection);
        break;
      }

      const float hitDistance = rayQueryGetIntersectionTEXT(query, true);
      const MeshInfo info = meshInfos[rayQueryGetIntersectionInstanceCustomIndexEXT(query, true)];
      coneWidth = coneWidthAt(coneWidth, coneSpread, hitDistance);

      const HitAttributes hit = hitAttributes(info, rayQueryGetIntersectionPrimitiveIndexEXT(query, true),
                                              rayQueryGetIntersectionBarycentricsEXT(query, true),
                                              rayQueryGetIntersectionObjectToWorldEXT(query, true),
                                              rayQueryGetIntersectionWorldToObjectEXT(query, true),
                                              rayDirection, coneWidth);

      surface.viewer = rayOrigin;
      surface.position = hit.position;
      surface.shadowOrigin = hit.position;
      surface.normal = hit.normal;
      surface.color = hit.color;
      surface.specular = hit.specular;
      reflectivity = info.reflectivity;

#ifdef VKE_PRIMARY_RAY_QUERY
      if (level == 1)
      {
        const vec4 clip = camera.projection * vec4(viewDirection * hitDistance, 1.0);
        depth = clip.z / clip.w;
      }
#endif
    }

    surface.depth = level;

    const uvec2 pointMask = pointLightsInRange(surface.position);
    const uvec2 spotMask = spotLightsInRange(surface.position);
    const vec3 lit = shadeDirectionalLights(shadeCulledLights(surface, pointMask, spotMask), surface);

    if (reflectivity <= 0.0 || !canTraceFrom(level))
    {
      color += throughput * lit;
      break;
    }

    color += throughput * (1.0 - reflectivity) * lit;
    throughput *= reflectivity;

    rayDirection = reflect(rayDirection, surface.normal);
    rayOrigin = surface.position;
    tMin = 0.1;
    tMax = 10000.0;
    traceNext = true;
  }

  imageStore(outputImage, pixel, vec4(color, 1.0));
  imageStore(depthImage, pixel, vec4(depth));
}
