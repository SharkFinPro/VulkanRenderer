#ifndef VKE_VOLUME_HIT_GLSL
#define VKE_VOLUME_HIT_GLSL

// A hit on a traced volume surface chunk, from its buffers and palette, shared by the volume closest hit shader and the
// ray query shading (RayQueryShading.glsl). The includer enables GL_EXT_buffer_reference,
// GL_EXT_buffer_reference_uvec2 and GL_EXT_nonuniform_qualifier.
#include "../common/VolumeMaterial.glsl"
#include "HitAttributes.glsl"
#include "RayCone.glsl"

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

// The attributes at a hit of the ray, whose cone is hitWidth wide there. The color is the palette's albedo.
HitAttributes volumeHitAttributes(uint chunkIndex, int primitive, vec2 barycentrics, mat4x3 objectToWorld,
                                  mat4x3 worldToObject, vec3 rayDirection, float hitWidth, bool backFace)
{
  const vec3 bary = vec3(1.0 - barycentrics.x - barycentrics.y, barycentrics.x, barycentrics.y);

  VolumeChunkInfo chunk = volumeChunks[chunkIndex];

  const uint i0 = chunk.indexBuffer.indices[primitive * 3 + 0];
  const uint i1 = chunk.indexBuffer.indices[primitive * 3 + 1];
  const uint i2 = chunk.indexBuffer.indices[primitive * 3 + 2];

  const VolumeVertex v0 = chunk.vertexBuffer.vertices[i0];
  const VolumeVertex v1 = chunk.vertexBuffer.vertices[i1];
  const VolumeVertex v2 = chunk.vertexBuffer.vertices[i2];

  const vec3 localPos = bary.x * vec3(v0.px, v0.py, v0.pz) + bary.y * vec3(v1.px, v1.py, v1.pz) +
                        bary.z * vec3(v2.px, v2.py, v2.pz);
  const vec3 localNormal = bary.x * vec3(v0.nx, v0.ny, v0.nz) + bary.y * vec3(v1.nx, v1.ny, v1.nz) +
                           bary.z * vec3(v2.nx, v2.ny, v2.nz);

  const vec3 fragPos = vec3(objectToWorld * vec4(localPos, 1.0));

  const mat3 linear = mat3(objectToWorld);
  const vec3 edge1 = linear * (vec3(v1.px, v1.py, v1.pz) - vec3(v0.px, v0.py, v0.pz));
  const vec3 edge2 = linear * (vec3(v2.px, v2.py, v2.pz) - vec3(v0.px, v0.py, v0.pz));
  const vec3 faceNormal = normalize(cross(edge1, edge2));

  vec3 normal = normalize(localNormal * mat3(worldToObject));

  // Double-sided: a back face (the surface seen from inside the solid) is lit as its other side. Which side the ray hit
  // is the hit's to say, as gl_FrontFacing says in the raster shader (VolumeSurface.frag): judged from the shading
  // normal, a face in front of the ray whose interpolated normal leans away from it (a thin lip) had its normal flipped
  // to face away from every light.
  if (backFace)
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
  const vec3 across = coneAcrossAxis(rayDirection, faceNormal, hitWidth);
  const vec3 along = coneAlongAxis(rayDirection, faceNormal, hitWidth);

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

  HitAttributes hit;
  hit.position = fragPos;
  hit.normal = normal;
  hit.color = totalWeight > 0.0 ? albedo / totalWeight : vec3(1.0);
  hit.specular = totalWeight > 0.0 ? specColor / totalWeight : vec3(1.0);

  return hit;
}

#endif
