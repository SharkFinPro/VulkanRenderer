#ifndef VKE_HIT_GEOMETRY_GLSL
#define VKE_HIT_GEOMETRY_GLSL

// A hit on a traced render object, from the merged geometry and the object's textures, shared by the object closest hit
// shader and the ray query shading (RayQueryShading.glsl). The includer enables GL_EXT_nonuniform_qualifier and
// includes RayCone.glsl first.

struct Vertex {
  vec3 pos;
  float padding1;
  vec3 normal;
  float padding2;
  vec2 texCoord;
  vec2 padding3;
};

struct MeshInfo {
  vec4 textureTransform; // The object's texture scale and offset (transformTextureCoord)
  uint vertexOffset;
  uint indexOffset;
  uint textureIndex;
  uint specularIndex;
  float reflectivity;
  float refractivity;
  float indexOfRefraction;
  uint flags;
};

// MeshInfo.flags: a two-sided object, whose back faces rays hit too
const uint meshTwoSidedFlag = 1u;

layout(binding = 3, set = 0) readonly buffer VertexBuffer {
  Vertex vertices[];
};

layout(binding = 4, set = 0) readonly buffer IndexBuffer {
  uint indices[];
};

layout(binding = 5, set = 0) readonly buffer MeshInfoBuffer {
  MeshInfo meshInfos[];
};

#include "../common/TextureTransform.glsl"
#include "HitAttributes.glsl"
#include "TracedTextures.glsl"

// The attributes at a hit of the ray, whose cone is hitWidth wide there
HitAttributes hitAttributes(MeshInfo info, uint primitive, vec2 barycentrics, mat4x3 objectToWorld, mat4x3 worldToObject,
                            vec3 rayDirection, float hitWidth)
{
  const vec3 bary = vec3(1.0 - barycentrics.x - barycentrics.y, barycentrics.x, barycentrics.y);

  const uint i0 = indices[info.indexOffset + primitive * 3 + 0];
  const uint i1 = indices[info.indexOffset + primitive * 3 + 1];
  const uint i2 = indices[info.indexOffset + primitive * 3 + 2];

  const Vertex v0 = vertices[info.vertexOffset + i0];
  const Vertex v1 = vertices[info.vertexOffset + i1];
  const Vertex v2 = vertices[info.vertexOffset + i2];

  const vec3 normal = normalize(bary.x * v0.normal   + bary.y * v1.normal   + bary.z * v2.normal);
  const vec2 modelTexCoord = bary.x * v0.texCoord + bary.y * v1.texCoord + bary.z * v2.texCoord;
  const vec2 texCoord = transformTextureCoord(modelTexCoord, info.textureTransform);

  // The pixel's footprint on the triangle, as texture gradients for the anisotropic filtering raster has
  const mat3 linear = mat3(objectToWorld);
  const vec3 edge1 = linear * (v1.pos - v0.pos);
  const vec3 edge2 = linear * (v2.pos - v0.pos);
  const vec3 faceNormal = normalize(cross(edge1, edge2));
  const vec3 across = coneAcrossAxis(rayDirection, faceNormal, hitWidth);
  const vec3 along = coneAlongAxis(rayDirection, faceNormal, hitWidth);
  // The gradients take the transform's scale too, which picks the mip level
  const vec2 scale = info.textureTransform.xy;
  const vec2 gradAcross =
    scale * footprintGradient(across, edge1, edge2, v1.texCoord - v0.texCoord, v2.texCoord - v0.texCoord);
  const vec2 gradAlong =
    scale * footprintGradient(along, edge1, edge2, v1.texCoord - v0.texCoord, v2.texCoord - v0.texCoord);

  const vec3 localPos = bary.x * v0.pos + bary.y * v1.pos + bary.z * v2.pos;

  HitAttributes hit;
  hit.position = vec3(objectToWorld * vec4(localPos, 1.0));
  hit.normal = normalize(normal * mat3(worldToObject));
  hit.color = textureGrad(textures[nonuniformEXT(info.textureIndex)], texCoord, gradAcross, gradAlong).rgb;
  hit.specular = textureGrad(textures[nonuniformEXT(info.specularIndex)], texCoord, gradAcross, gradAlong).rgb;

  return hit;
}

#endif
