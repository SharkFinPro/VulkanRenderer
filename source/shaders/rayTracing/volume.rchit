#version 460
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_ray_tracing : require
#extension GL_EXT_buffer_reference : require
#extension GL_EXT_nonuniform_qualifier : require
#extension GL_EXT_buffer_reference_uvec2 : require
#include "../common/Lighting.glsl"
#include "../common/VolumeMaterial.glsl"
#include "InstanceMasks.glsl"
#include "RayCone.glsl"
#include "RayPayload.glsl"
#include "RayRecursion.glsl"
#include "CloudDensity.glsl"
#include "CloudMarch.glsl"
#include "CloudShadow.glsl"

layout(binding = 0, set = 0) uniform accelerationStructureEXT tlas;

layout(location = 0) rayPayloadInEXT RayPayload payload;

layout(location = 1) rayPayloadEXT bool isShadowed;

hitAttributeEXT vec2 barycentrics;

// Mirrors VolumeVertex, spelled out in scalars so std430 gives the same 32-byte layout
struct VolumeVertex {
  float px, py, pz;
  float nx, ny, nz;
  uint materials;
  uint weights;
};

layout(buffer_reference, std430) readonly buffer VertexRef {
  VolumeVertex vertices[];
};

layout(buffer_reference, std430) readonly buffer IndexRef {
  uint indices[];
};

// The palette's uniform block (VolumePaletteData), read through its device address
layout(buffer_reference, std430) readonly buffer PaletteRef {
  vec4 textureScales[maxVolumeMaterials];
  uint materialCount;
};

// Mirrors VolumeChunkInfo in RayTracer.h: 32 bytes
struct VolumeChunkInfo {
  VertexRef vertexBuffer;
  IndexRef indexBuffer;
  PaletteRef palette;
  uint paletteIndex;
  uint padding;
};

layout(binding = 8, set = 0) readonly buffer VolumeChunkBuffer {
  VolumeChunkInfo volumeChunks[];
};

// Albedo and specular arrays of this frame's palettes: palette i is at 2i and 2i + 1
layout(binding = 9, set = 0) uniform sampler2DArray volumePaletteArrays[64];

layout(set = 1, binding = 1) readonly buffer PointLights {
  PointLight pointLights[];
};

layout(set = 1, binding = 2) readonly buffer SpotLights {
  SpotLight spotLights[];
};

layout(set = 1, binding = 6) readonly buffer DirectionalLights {
  DirectionalLight directionalLights[];
};

// Starts off the surface along the normal facing the ray, since facing culling is off and a ray from the hit point could
// hit its own triangle again
bool isOccluded(int depth, vec3 fragPos, vec3 normal, vec3 lightPosition)
{
  if (!canTraceFrom(depth))
  {
    return false;
  }

  const vec3 origin = fragPos + normal * 0.01;
  const vec3 toLight = lightPosition - origin;

  isShadowed = true;
  traceRayEXT(
    tlas,
    gl_RayFlagsTerminateOnFirstHitEXT | gl_RayFlagsSkipClosestHitShaderEXT,
    shadowCasterMask,
    0,
    0,
    1,
    origin,
    0.001,
    normalize(toLight),
    length(toLight) - 0.001,
    1
  );

  return isShadowed;
}

// A directional light has no position: the ray along the light vector has no end
bool isOccludedAlongDirection(int depth, vec3 fragPos, vec3 normal, vec3 toLight)
{
  if (!canTraceFrom(depth))
  {
    return false;
  }

  const vec3 origin = fragPos + normal * 0.01;

  isShadowed = true;
  traceRayEXT(
    tlas,
    gl_RayFlagsTerminateOnFirstHitEXT | gl_RayFlagsSkipClosestHitShaderEXT,
    shadowCasterMask,
    0,
    0,
    1,
    origin,
    0.001,
    toLight,
    1.0e30,
    1
  );

  return isShadowed;
}

// The share of a positional light that reaches the surface: none behind a solid, else what the cloud lets through
float litFraction(int depth, vec3 fragPos, vec3 normal, vec3 lightPosition)
{
  if (isOccluded(depth, fragPos, normal, lightPosition))
  {
    return 0.0;
  }

  const vec3 toLight = lightPosition - fragPos;

  return cloudTransmittance(fragPos, normalize(toLight), length(toLight));
}

// The same for a directional light
float litFractionAlongDirection(int depth, vec3 fragPos, vec3 normal, vec3 toLight)
{
  return isOccludedAlongDirection(depth, fragPos, normal, toLight) ? 0.0 : cloudTransmittance(fragPos, toLight, 1.0e30);
}

// What the point and spot lights shade: the hit, and the level it runs at
struct Surface {
  int depth;
  vec3 position;
  vec3 normal;
  vec3 albedo;
  vec3 specular;
};

// What one point light adds at the surface
vec3 shadePointLight(int i, Surface surface)
{
  const int depth = surface.depth;
  const vec3 fragPos = surface.position;
  const vec3 normal = surface.normal;
  const vec3 albedo = surface.albedo;
  const vec3 specColor = surface.specular;

  const PointLight light = pointLights[i];

  float attenuation = lightAttenuation(light.range, light.position, fragPos);
  if (attenuation <= 0.0)
  {
    return vec3(0);
  }

  float lit = 0.0;
  if (facesLight(normal, fragPos, light.position))
  {
    lit = light.shadowMapIndex != noShadowsIndex ? litFraction(depth, fragPos, normal, light.position) : 1.0;
  }

  if (lit > 0.0)
  {
    return SpecularMapPointLightAffect(light, albedo, specColor, normal, fragPos, gl_WorldRayOriginEXT, 32, lit);
  }
  else
  {
    return ambientLight(light.ambient, albedo, light.color, attenuation);
  }
}

// What one spot light adds at the surface
vec3 shadeSpotLight(int i, Surface surface)
{
  const int depth = surface.depth;
  const vec3 fragPos = surface.position;
  const vec3 normal = surface.normal;
  const vec3 albedo = surface.albedo;
  const vec3 specColor = surface.specular;

  const SpotLight light = spotLights[i];

  float attenuation = lightAttenuation(light.range, light.position, fragPos);
  if (attenuation <= 0.0)
  {
    return vec3(0);
  }

  float lit = 0.0;
  if (isInSpotlight(light, fragPos) && facesLight(normal, fragPos, light.position))
  {
    lit = light.shadowMapIndex != noShadowsIndex ? litFraction(depth, fragPos, normal, light.position) : 1.0;
  }

  if (lit > 0.0)
  {
    return SpecularMapSpotLightAffect(light, albedo, specColor, normal, fragPos, gl_WorldRayOriginEXT, 32, lit);
  }
  else
  {
    return ambientLight(light.ambient, albedo, light.color, attenuation);
  }
}

#include "HitLights.glsl"

void main()
{
  // The level this hit runs at, read before any trace below changes the payload
  const int depth = payload.depth;

  const vec3 bary = vec3(1.0 - barycentrics.x - barycentrics.y, barycentrics.x, barycentrics.y);

  VolumeChunkInfo chunk = volumeChunks[gl_InstanceCustomIndexEXT];

  const uint i0 = chunk.indexBuffer.indices[gl_PrimitiveID * 3 + 0];
  const uint i1 = chunk.indexBuffer.indices[gl_PrimitiveID * 3 + 1];
  const uint i2 = chunk.indexBuffer.indices[gl_PrimitiveID * 3 + 2];

  const VolumeVertex v0 = chunk.vertexBuffer.vertices[i0];
  const VolumeVertex v1 = chunk.vertexBuffer.vertices[i1];
  const VolumeVertex v2 = chunk.vertexBuffer.vertices[i2];

  const vec3 localPos = bary.x * vec3(v0.px, v0.py, v0.pz) + bary.y * vec3(v1.px, v1.py, v1.pz) + bary.z * vec3(v2.px, v2.py, v2.pz);
  const vec3 localNormal = bary.x * vec3(v0.nx, v0.ny, v0.nz) + bary.y * vec3(v1.nx, v1.ny, v1.nz) + bary.z * vec3(v2.nx, v2.ny, v2.nz);

  const vec3 fragPos = vec3(gl_ObjectToWorldEXT * vec4(localPos, 1.0));

  const mat3 objectToWorld = mat3(gl_ObjectToWorldEXT);
  const vec3 edge1 = objectToWorld * (vec3(v1.px, v1.py, v1.pz) - vec3(v0.px, v0.py, v0.pz));
  const vec3 edge2 = objectToWorld * (vec3(v2.px, v2.py, v2.pz) - vec3(v0.px, v0.py, v0.pz));
  const vec3 faceNormal = normalize(cross(edge1, edge2));

  vec3 normal = normalize(localNormal * mat3(gl_WorldToObjectEXT));

  // Double-sided: a back face (the surface seen from inside the solid) is lit as its other side. Which side the ray hit is
  // the hit kind's to say, as gl_FrontFacing says in the raster shader (VolumeSurface.frag): judged from the shading
  // normal, a face in front of the ray whose interpolated normal leans away from it (a thin lip) had its normal flipped to
  // face away from every light.
  if (gl_HitKindEXT == gl_HitKindBackFacingTriangleEXT)
  {
    normal = -normal;
  }

  // A triangle's corners list the same materials, so the first corner's say which; the weights blend by barycentrics
  const uint materials = v0.materials;
  vec4 weights = vec4(0.0);
  for (uint i = 0; i < 4; i++)
  {
    weights[i] = bary.x * float((v0.weights >> (8 * i)) & 0xFFu) + bary.y * float((v1.weights >> (8 * i)) & 0xFFu) +
                 bary.z * float((v2.weights >> (8 * i)) & 0xFFu);
  }
  weights /= 255.0;

  const vec3 axisWeights = triplanarWeights(normal);

  // The pixel's footprint on the triangle, projected like the position for each triplanar axis
  const float width = coneWidthAt(payload.coneWidth, payload.coneSpread, gl_HitTEXT);
  const vec3 across = coneAcrossAxis(gl_WorldRayDirectionEXT, faceNormal, width);
  const vec3 along = coneAlongAxis(gl_WorldRayDirectionEXT, faceNormal, width);

  const uint albedoArrayIndex = 2 * chunk.paletteIndex;
  const uint specularArrayIndex = albedoArrayIndex + 1;

  vec3 albedo = vec3(0.0);
  vec3 specColor = vec3(0.0);
  float totalWeight = 0.0;

  for (int slot = 0; slot < 4; slot++)
  {
    const float materialWeight = weights[slot];
    if (materialWeight <= 0.0)
    {
      continue;
    }

    const uint layerIndex = ((materials >> (8 * slot)) & 0xFFu) % chunk.palette.materialCount;
    const float layer = float(layerIndex);
    const float scale = chunk.palette.textureScales[layerIndex].x;

    for (int axis = 0; axis < 3; axis++)
    {
      if (axisWeights[axis] <= 0.0)
      {
        continue;
      }

      const vec2 uv = projectAxis(axis, fragPos) * scale;
      const vec2 gradAcross = projectAxis(axis, across) * scale;
      const vec2 gradAlong = projectAxis(axis, along) * scale;
      const float weight = materialWeight * axisWeights[axis];

      albedo += weight *
        textureGrad(volumePaletteArrays[nonuniformEXT(albedoArrayIndex)], vec3(uv, layer), gradAcross, gradAlong).rgb;
      specColor += weight *
        textureGrad(volumePaletteArrays[nonuniformEXT(specularArrayIndex)], vec3(uv, layer), gradAcross, gradAlong).rgb;
    }

    totalWeight += materialWeight;
  }

  albedo = totalWeight > 0.0 ? albedo / totalWeight : vec3(1.0);
  specColor = totalWeight > 0.0 ? specColor / totalWeight : vec3(1.0);

  const Surface surface = Surface(depth, fragPos, normal, albedo, specColor);

  vec3 result = vec3(0);
  if (lightsFitCullEntries())
  {
    for (int i = 0; i < numPointLights; i++)
    {
      result += shadePointLight(i, surface);
    }

    for (int i = 0; i < numSpotLights; i++)
    {
      result += shadeSpotLight(i, surface);
    }
  }
  else
  {
    LightTypeWalk points = startHitLights(false);
    for (int i = nextHitLight(points, fragPos); i >= 0; i = nextHitLight(points, fragPos))
    {
      result += shadePointLight(i, surface);
    }

    LightTypeWalk spots = startHitLights(true);
    for (int i = nextHitLight(spots, fragPos); i >= 0; i = nextHitLight(spots, fragPos))
    {
      result += shadeSpotLight(i, surface);
    }
  }

  for (int i = 0; i < numDirectionalLights; i++)
  {
    const DirectionalLight light = directionalLights[i];

    float lit = 0.0;
    if (facesDirectionalLight(normal, light.direction))
    {
      lit = light.shadowMapIndex != noShadowsIndex
            ? litFractionAlongDirection(depth, fragPos, normal, -light.direction)
            : 1.0;
    }

    if (lit > 0.0)
    {
      result += SpecularMapDirectionalLightAffect(light, albedo, specColor, normal, fragPos,
                                                  gl_WorldRayOriginEXT, 32, lit);
    }
    else
    {
      result += ambientLight(light.ambient, albedo, light.color, 1.0);
    }
  }

  payload.color = result;
  payload.hitDistance = gl_HitTEXT;
}
