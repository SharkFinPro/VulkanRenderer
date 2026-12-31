// A ray traced view shaded in one compute shader with ray queries, in place of the ray tracing pipeline: the same light
// as its hit shaders, from the code they share, with the rays they recurse on followed in a loop. The first surface of
// a pixel comes from the view's G-buffer, or from a ray query of its own when the includer defines
// VKE_PRIMARY_RAY_QUERY. It draws everything but clouds (renderer3D/RayQueryShading.h); what a view does not hold is
// compiled out by the specialization constants below.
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
#include "RayCone.glsl"
#include "RayRecursion.glsl"
#include "Refraction.glsl"
#include "HitGeometry.glsl"
#include "VolumeHit.glsl"
#include "FoliageHit.glsl"
#include "../foliage/FoliageCutout.glsl"
#ifndef VKE_PRIMARY_RAY_QUERY
#include "../common/GBufferNormal.glsl"
#include "../common/DeferredPosition.glsl"
#include "../common/LodError.glsl"
#endif

layout(local_size_x = 8, local_size_y = 8) in;

// Mirror RayQueryFeatures in renderer3D/RayQueryShading.h, in bit order
layout(constant_id = 0) const bool hasGlass = false;
layout(constant_id = 1) const bool hasFoliage = false;
layout(constant_id = 2) const bool hasVolume = false;
layout(constant_id = 3) const bool hasManyLights = false;
layout(constant_id = 4) const bool hasTwoSided = false;
layout(constant_id = 5) const bool hasAlphaCutouts = false;
layout(constant_id = 6) const bool hasMaskedLights = false;
#define VKE_MASKED_LIGHTS hasMaskedLights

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

// Whether the surface being lit is a volume surface's
bool onVolume = false;
// Whether its shadow rays start away from it, and so aim at their light from there
bool aimsFromOrigin = false;

#define VKE_SHADOW_RAY_AIMS_FROM_ORIGIN aimsFromOrigin
#include "HitShading.glsl"
#include "GlassContact.glsl"
#define VKE_LIGHTS_RAY_HIT
#include "../foliage/FoliageShading.glsl"

// The hit group offsets of the TLAS instances that are not render objects (RayTracer::populateInstances)
const uint volumeHitGroup = 2u;
const uint foliageHitGroup = 3u;

// A ray that waits while another is followed: what it adds to the pixel is weighted by what the surfaces before it let
// through
struct PathRay {
  vec3 origin;
  vec3 direction;
  float tMin;
  float tMax;
  float weight;
  float coneWidth; // At the origin
  int level;       // The recursion level its hit shader would run at
  bool insideGlass;
};

// The point and spot lights as object.rchit takes them, then the directional ones
vec3 shadeAllLights(Surface surface)
{
  vec3 result = vec3(0);

  if (!hasManyLights || lightsFitCullEntries())
  {
    result = shadeCulledLights(surface, pointLightsInRange(surface.position), spotLightsInRange(surface.position));
  }
  else
  {
    result = shadeHierarchyLights(false, surface);
    result += shadeHierarchyLights(true, surface);
  }

  return shadeDirectionalLights(result, surface);
}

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
  // How far along the normal the rays from the G-buffer's surface start: 0 but for a coarser level of detail
  float lift = 0.0;

  // The ray being followed, at recursion level level: what it adds is weighted by throughput, and coneWidth is its
  // cone's width at the origin, then at the hit
  vec3 color = vec3(0.0);
  float throughput = 1.0;
  int level = 1;
  bool insideGlass = false;
  // The rays waiting while another is followed. Only glass splits a ray, and the deepest is followed first, so there is
  // at most one for each level below the first.
  PathRay pending[rayRecursionDepth - 1];
  int pendingCount = 0;
  float reflectivity = 0.0;
  float refractivity = 0.0;
  float indexOfRefraction = 1.0;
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

    surface.shadowOrigin = deferredShadowOrigin(surface.position, surface.normal, rayDirection, viewDepth,
                                                camera.nearPlane, depthPerUnitDistance, coneSpread * hitDistance);
    // The lifted origin would carry a ray that keeps the position's direction past its light
    aimsFromOrigin = true;

    // A volume surface (GBufferVolumeSurface.frag), off which volume.rchit's shadow rays start along the normal
    if (hasVolume && albedo.a < 0.9)
    {
      onVolume = true;
      surface.shadowOrigin += surface.normal * 0.01;
    }
    else
    {
      // The rays meet the model itself, which a coarser level drawn here may lie inside of by its error
      lift = decodeLodError(albedo.a) * viewDepth / abs(camera.projection[1][1]);
      surface.shadowOrigin += surface.normal * lift;
    }

    reflectivity = specular.a;
    coneWidth = coneWidthAt(0.0, coneSpread, hitDistance);
    tracedConeWidth = coneWidth;
  }
#endif

  // Each pass shades what one ray reaches and picks the next: what the hit shaders' recursion does, their mix()
  // unrolled into a sum weighted by what the surfaces before let through
  for (;;)
  {
    bool goesOn = false;
    bool lit = true; // Whether there is a surface to light

    // The ray that goes on from glass: where it starts, how it bends and what of the pixel it carries
    bool bends = false;
    Bend bend;
    vec3 bendOrigin;
    float bendWeight;
    int bendLevel;
    bool sheet = false; // Whether this pass's surface is a two-sided object's

    if (traceNext)
    {
      // Rays inside glass must see the back faces; only foliage and cut-out objects are not opaque, and their
      // candidates hit only where the texture is not clear
      const uint facing = hasGlass && insideGlass ? gl_RayFlagsNoneEXT : gl_RayFlagsCullBackFacingTrianglesEXT;
      const uint opacity = hasFoliage || hasAlphaCutouts ? gl_RayFlagsNoneEXT : gl_RayFlagsOpaqueEXT;

      rayQueryEXT query;
      rayQueryInitializeEXT(query, tlas, facing | opacity, camera.cullMask, rayOrigin, tMin, rayDirection, tMax);

      while (rayQueryProceedEXT(query))
      {
        if (hasAlphaCutouts &&
            (!hasFoliage ||
             rayQueryGetIntersectionInstanceShaderBindingTableRecordOffsetEXT(query, false) != foliageHitGroup))
        {
          // As object.rahit
          const float width = coneWidthAt(coneWidth, coneSpread, rayQueryGetIntersectionTEXT(query, false));

          if (VKE_CANDIDATE_PASSES_CUTOUT(query, rayDirection, width))
          {
            rayQueryConfirmIntersectionEXT(query);
          }
        }
        else if (hasFoliage)
        {
          // As foliage.rahit passes the rays through the clear texels
          const float width = coneWidthAt(coneWidth, coneSpread, rayQueryGetIntersectionTEXT(query, false));
          const FoliageSurface leaf = foliageSurface(rayQueryGetIntersectionGeometryIndexEXT(query, false),
                                                     rayQueryGetIntersectionPrimitiveIndexEXT(query, false),
                                                     rayQueryGetIntersectionBarycentricsEXT(query, false),
                                                     rayDirection, width);

          if (leaf.color.a >= FOLIAGE_DISCARD_ALPHA)
          {
            rayQueryConfirmIntersectionEXT(query);
          }
        }
      }

      if (rayQueryGetIntersectionTypeEXT(query, true) == gl_RayQueryCommittedIntersectionNoneEXT)
      {
        color += throughput * skyColor(rayDirection);

        // With no ray waiting this ends the pixel here; the opaque pipeline is faster for saying so
        if (!hasGlass)
        {
          break;
        }

        lit = false;
      }
      else
      {
        const float hitDistance = rayQueryGetIntersectionTEXT(query, true);
        const uint hitGroup = hasVolume || hasFoliage
                              ? rayQueryGetIntersectionInstanceShaderBindingTableRecordOffsetEXT(query, true)
                              : 0u;
        coneWidth = coneWidthAt(coneWidth, coneSpread, hitDistance);
        tracedConeWidth = coneWidth;

#ifdef VKE_PRIMARY_RAY_QUERY
        if (level == 1)
        {
          const vec4 clip = camera.projection * vec4(viewDirection * hitDistance, 1.0);
          depth = clip.z / clip.w;
        }
#endif

        surface.viewer = rayOrigin;

        if (hasFoliage && hitGroup == foliageHitGroup)
        {
          // As foliage.rchit: the leaf over what the ray sees past it, with the incoming ray's facing
          const FoliageSurface leaf = foliageSurface(rayQueryGetIntersectionGeometryIndexEXT(query, true),
                                                     rayQueryGetIntersectionPrimitiveIndexEXT(query, true),
                                                     rayQueryGetIntersectionBarycentricsEXT(query, true),
                                                     rayDirection, coneWidth);
          const float alpha = leaf.color.a * leaf.color.a;
          const bool blends = alpha < 1.0 && canTraceFrom(level);

          color += throughput * (blends ? alpha : 1.0) * foliageLighting(leaf.color.rgb, leaf.position);
          lit = false;

          if (blends)
          {
            throughput *= 1.0 - alpha;
            rayOrigin += rayDirection * (hitDistance + 0.001);
            coneWidth = coneWidthAt(coneWidth, coneSpread, 0.001);
            tMin = 0.001;
            tMax = 10000.0;
            level++;
            goesOn = true;
          }
        }
        else if (hasVolume && hitGroup == volumeHitGroup)
        {
          const HitAttributes hit = volumeHitAttributes(rayQueryGetIntersectionInstanceCustomIndexEXT(query, true),
                                                        rayQueryGetIntersectionPrimitiveIndexEXT(query, true),
                                                        rayQueryGetIntersectionBarycentricsEXT(query, true),
                                                        rayQueryGetIntersectionObjectToWorldEXT(query, true),
                                                        rayQueryGetIntersectionWorldToObjectEXT(query, true),
                                                        rayDirection, coneWidth,
                                                        !rayQueryGetIntersectionFrontFaceEXT(query, true));

          onVolume = true;
          aimsFromOrigin = true;
          surface.position = hit.position;
          // Off the surface along the normal, as volume.rchit's shadow rays start
          surface.shadowOrigin = hit.position + hit.normal * 0.01;
          surface.normal = hit.normal;
          surface.color = hit.color;
          surface.specular = hit.specular;
          reflectivity = 0.0;
          refractivity = 0.0;
        }
        else
        {
          MeshInfo info = meshInfos[rayQueryGetIntersectionInstanceCustomIndexEXT(query, true)];
          const HitAttributes hit = hitAttributes(info, rayQueryGetIntersectionPrimitiveIndexEXT(query, true),
                                                  rayQueryGetIntersectionBarycentricsEXT(query, true),
                                                  rayQueryGetIntersectionObjectToWorldEXT(query, true),
                                                  rayQueryGetIntersectionWorldToObjectEXT(query, true),
                                                  rayDirection, coneWidth);

          onVolume = false;
          aimsFromOrigin = false;
          surface.position = hit.position;
          surface.shadowOrigin = hit.position;
          surface.normal = hit.normal;
          surface.color = hit.color;
          surface.specular = hit.specular;
          reflectivity = info.reflectivity;
          refractivity = info.refractivity;
          indexOfRefraction = info.indexOfRefraction;

          sheet = hasTwoSided && (info.flags & meshTwoSidedFlag) != 0u;

          // Only a ray inside glass or one that meets a two-sided object hits a back face, every other ray culls them
          if ((hasGlass || hasTwoSided) && !rayQueryGetIntersectionFrontFaceEXT(query, true))
          {
            surface.normal = -surface.normal;

            // Where the ray leaves the glass it only transmits: no lights, reflection or blend. A sheet's back is a
            // surface like its front.
            if (hasGlass && !sheet && refractivity > 0.0)
            {
              bends = true;
              bend = isTouched(level, hit.position, rayDirection, camera.cullMask)
                     ? Bend(rayDirection, false)
                     : bendAtSurface(rayDirection, surface.normal, indexOfRefraction, false);
              bendOrigin = glassRayOrigin(hit.position, rayDirection, bend);
              bendWeight = throughput;
              bendLevel = level;
              lit = false;
            }
          }
        }
      }
    }

    if (lit)
    {
      surface.depth = level;

      const vec3 shaded = shadeAllLights(surface);
      const bool refracts = hasGlass && refractivity > 0.0;
      const float solid = refracts ? throughput * (1.0 - refractivity) : throughput;
      const bool reflects = reflectivity > 0.0 && canTraceFrom(level);

      color += solid * (reflects ? 1.0 - reflectivity : 1.0) * shaded;

      // Before the reflection takes the ray over
      if (refracts)
      {
        bends = true;
        bend = sheet ? passSheet(rayDirection, insideGlass)
                     : bendAtSurface(rayDirection, surface.normal, indexOfRefraction, true);
        bendOrigin = sheet ? sheetRayOrigin(surface.position, bend.direction)
                           : glassRayOrigin(surface.position, rayDirection, bend);
        bendWeight = throughput * refractivity;
        bendLevel = level;
      }

      if (reflects)
      {
        throughput = solid * reflectivity;
        rayDirection = reflect(rayDirection, surface.normal);
        rayOrigin = surface.position + surface.normal * lift;
        tMin = 0.1;
        tMax = 10000.0;
        insideGlass = false;
        level++;
        goesOn = true;
      }
    }

    // As traceThroughGlass in object.rchit: the sky stands in past the recursion limit
    if (hasGlass && bends)
    {
      if (!canTraceFrom(bendLevel))
      {
        color += bendWeight * skyColor(bend.direction);
      }
      else
      {
        const PathRay next = PathRay(bendOrigin, bend.direction, 0.0, 10000.0, bendWeight, coneWidth, bendLevel + 1,
                                     bend.insideGlass);

        // Behind the reflection, where there is one
        if (goesOn)
        {
          pending[pendingCount++] = next;
        }
        else
        {
          rayOrigin = next.origin;
          rayDirection = next.direction;
          tMin = next.tMin;
          tMax = next.tMax;
          throughput = next.weight;
          level = next.level;
          insideGlass = next.insideGlass;
          goesOn = true;
        }
      }
    }

    if (!goesOn)
    {
      if (!hasGlass || pendingCount == 0)
      {
        break;
      }

      const PathRay next = pending[--pendingCount];
      rayOrigin = next.origin;
      rayDirection = next.direction;
      tMin = next.tMin;
      tMax = next.tMax;
      throughput = next.weight;
      coneWidth = next.coneWidth;
      level = next.level;
      insideGlass = next.insideGlass;
    }

    // Every further surface is the model itself
    lift = 0.0;
    traceNext = true;
  }

  imageStore(outputImage, pixel, vec4(color, 1.0));
  imageStore(depthImage, pixel, vec4(depth));
}
