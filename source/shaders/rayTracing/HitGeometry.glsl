#ifndef VKE_HIT_GEOMETRY_GLSL
#define VKE_HIT_GEOMETRY_GLSL

// A hit on a traced render object, from its model's buffers and the object's textures, shared by the object closest hit
// shader and the ray query shading (RayQueryShading.glsl). The includer enables GL_EXT_buffer_reference and
// GL_EXT_nonuniform_qualifier and includes RayCone.glsl first.
#include "IndexRef.glsl"

// Mirrors Vertex.h: 48 bytes, which is also its std430 array stride
struct Vertex {
  vec3 pos;
  float padding1;
  vec3 normal;
  float padding2;
  vec2 texCoord;
  vec2 padding3;
};

// A model's vertex buffer, through its device address
layout(buffer_reference, std430) readonly buffer ModelVertexRef {
  Vertex vertices[];
};

// Mirrors MeshInfo in RayTracer.h: 64 bytes
struct MeshInfo {
  vec4 textureTransform; // The object's texture scale and offset (transformTextureCoord)
  ModelVertexRef vertexBuffer;
  IndexRef indexBuffer;
  uint textureIndex;
  uint specularIndex;
  float reflectivity;
  float refractivity;
  float indexOfRefraction;
  uint flags;
  // Rays pass the texels of the texture at textureIndex with less alpha; 0 for an opaque instance
  float alphaCutoff;
};

// MeshInfo.flags: a two-sided object, whose back faces rays hit too
const uint meshTwoSidedFlag = 1u;

layout(binding = 5, set = 0) readonly buffer MeshInfoBuffer {
  MeshInfo meshInfos[];
};

#include "../common/TextureTransform.glsl"
#include "HitAttributes.glsl"
#include "TracedTextures.glsl"

// What a hit needs of its triangle: the corners, their weights, and where the textures are sampled
struct HitTriangle {
  Vertex v0;
  Vertex v1;
  Vertex v2;
  vec3 bary;
  vec2 texCoord;
  // The pixel's footprint on the triangle, as texture gradients for the anisotropic filtering raster has
  vec2 gradAcross;
  vec2 gradAlong;
};

// The triangle of a hit of the ray, whose cone is hitWidth wide there
HitTriangle hitTriangle(MeshInfo info, uint primitive, vec2 barycentrics, mat4x3 objectToWorld, vec3 rayDirection,
                        float hitWidth)
{
  HitTriangle tri;
  tri.bary = vec3(1.0 - barycentrics.x - barycentrics.y, barycentrics.x, barycentrics.y);

  const uint i0 = info.indexBuffer.indices[primitive * 3 + 0];
  const uint i1 = info.indexBuffer.indices[primitive * 3 + 1];
  const uint i2 = info.indexBuffer.indices[primitive * 3 + 2];

  tri.v0 = info.vertexBuffer.vertices[i0];
  tri.v1 = info.vertexBuffer.vertices[i1];
  tri.v2 = info.vertexBuffer.vertices[i2];

  const vec2 modelTexCoord =
    tri.bary.x * tri.v0.texCoord + tri.bary.y * tri.v1.texCoord + tri.bary.z * tri.v2.texCoord;
  tri.texCoord = transformTextureCoord(modelTexCoord, info.textureTransform);

  const mat3 linear = mat3(objectToWorld);
  const vec3 edge1 = linear * (tri.v1.pos - tri.v0.pos);
  const vec3 edge2 = linear * (tri.v2.pos - tri.v0.pos);
  const vec3 faceNormal = normalize(cross(edge1, edge2));
  const vec3 across = coneAcrossAxis(rayDirection, faceNormal, hitWidth);
  const vec3 along = coneAlongAxis(rayDirection, faceNormal, hitWidth);
  const vec2 uvEdge1 = tri.v1.texCoord - tri.v0.texCoord;
  const vec2 uvEdge2 = tri.v2.texCoord - tri.v0.texCoord;
  // The gradients take the transform's scale too, which picks the mip level
  const vec2 scale = info.textureTransform.xy;
  tri.gradAcross = scale * footprintGradient(across, edge1, edge2, uvEdge1, uvEdge2);
  tri.gradAlong = scale * footprintGradient(along, edge1, edge2, uvEdge1, uvEdge2);

  return tri;
}

// The attributes at a hit of the ray, whose cone is hitWidth wide there
HitAttributes hitAttributes(MeshInfo info, uint primitive, vec2 barycentrics, mat4x3 objectToWorld,
                            mat4x3 worldToObject, vec3 rayDirection, float hitWidth)
{
  const HitTriangle tri = hitTriangle(info, primitive, barycentrics, objectToWorld, rayDirection, hitWidth);

  const vec3 normal = normalize(tri.bary.x * tri.v0.normal + tri.bary.y * tri.v1.normal + tri.bary.z * tri.v2.normal);
  const vec3 localPos = tri.bary.x * tri.v0.pos + tri.bary.y * tri.v1.pos + tri.bary.z * tri.v2.pos;

  HitAttributes hit;
  hit.position = vec3(objectToWorld * vec4(localPos, 1.0));
  hit.normal = normalize(normal * mat3(worldToObject));
  hit.color = textureGrad(textures[nonuniformEXT(info.textureIndex)], tri.texCoord, tri.gradAcross, tri.gradAlong).rgb;
  hit.specular = textureGrad(textures[nonuniformEXT(info.specularIndex)], tri.texCoord, tri.gradAcross,
                             tri.gradAlong).rgb;

  return hit;
}

// Whether the ray meets a cut-out object's surface at this hit rather than passing through a clear texel, as the raster
// passes discard them. instance is its custom index.
bool passesCutout(uint instance, uint primitive, vec2 barycentrics, mat4x3 objectToWorld, vec3 rayDirection,
                  float hitWidth)
{
  MeshInfo info = meshInfos[instance];
  const HitTriangle tri = hitTriangle(info, primitive, barycentrics, objectToWorld, rayDirection, hitWidth);

  return textureGrad(textures[nonuniformEXT(info.textureIndex)], tri.texCoord, tri.gradAcross, tri.gradAlong).a >=
         info.alphaCutoff;
}

// The same for the candidate of a ray query, whose triangle candidates that are not foliage are cut-out objects
#define VKE_CANDIDATE_PASSES_CUTOUT(query, rayDirection, hitWidth)                  \
  passesCutout(rayQueryGetIntersectionInstanceCustomIndexEXT(query, false),         \
               rayQueryGetIntersectionPrimitiveIndexEXT(query, false),              \
               rayQueryGetIntersectionBarycentricsEXT(query, false),                \
               rayQueryGetIntersectionObjectToWorldEXT(query, false), rayDirection, hitWidth)

#endif
