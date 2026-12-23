#ifndef VKE_FOLIAGE_HIT_GLSL
#define VKE_FOLIAGE_HIT_GLSL

// The surface a ray hit on traced foliage, shared by its any hit (alpha cutout) and closest hit (lighting) shaders. The
// foliage BLAS holds one geometry per traced submission, each a non-indexed triangle list of world-space vertices.
#include "../foliage/FoliageVertex.glsl"
#include "RayCone.glsl"

// Mirrors FoliageGeometryInfo in FoliageTracer.h: 16 bytes
struct FoliageGeometryInfo {
  FoliageVertexRef vertices;
  uint firstVertex;
  uint textureIndex;
};

layout(binding = 10, set = 0) readonly buffer FoliageGeometryBuffer {
  FoliageGeometryInfo foliageGeometries[];
};

layout(binding = 11, set = 0) uniform sampler2D textures[];

struct FoliageSurface {
  vec3 position;
  vec4 color;
};

// coneWidth is the ray cone's width at the hit
FoliageSurface foliageSurface(vec2 barycentrics, const float coneWidth)
{
  FoliageGeometryInfo geometry = foliageGeometries[gl_GeometryIndexEXT];
  const uint first = geometry.firstVertex + 3 * gl_PrimitiveID;

  const FoliageVertex v0 = geometry.vertices.vertices[first];
  const FoliageVertex v1 = geometry.vertices.vertices[first + 1];
  const FoliageVertex v2 = geometry.vertices.vertices[first + 2];

  const vec3 p0 = vec3(v0.px, v0.py, v0.pz);
  const vec3 p1 = vec3(v1.px, v1.py, v1.pz);
  const vec3 p2 = vec3(v2.px, v2.py, v2.pz);
  const vec2 t0 = vec2(v0.u, v0.v);
  const vec2 t1 = vec2(v1.u, v1.v);
  const vec2 t2 = vec2(v2.u, v2.v);

  const vec3 bary = vec3(1.0 - barycentrics.x - barycentrics.y, barycentrics.x, barycentrics.y);

  FoliageSurface surface;
  surface.position = bary.x * p0 + bary.y * p1 + bary.z * p2;
  const vec2 texCoord = bary.x * t0 + bary.y * t1 + bary.z * t2;

  // The pixel's footprint on the triangle, as texture gradients for the anisotropic filtering raster has
  const uint textureIndex = geometry.textureIndex;
  const vec3 edge1 = p1 - p0;
  const vec3 edge2 = p2 - p0;
  const vec3 faceNormal = normalize(cross(edge1, edge2));
  const vec3 across = coneAcrossAxis(gl_WorldRayDirectionEXT, faceNormal, coneWidth);
  const vec3 along = coneAlongAxis(gl_WorldRayDirectionEXT, faceNormal, coneWidth);
  const vec2 gradAcross = footprintGradient(across, edge1, edge2, t1 - t0, t2 - t0);
  const vec2 gradAlong = footprintGradient(along, edge1, edge2, t1 - t0, t2 - t0);

  surface.color = textureGrad(textures[nonuniformEXT(textureIndex)], texCoord, gradAcross, gradAlong);

  return surface;
}

#endif
