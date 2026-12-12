#ifndef VKE_FOLIAGE_HIT_GLSL
#define VKE_FOLIAGE_HIT_GLSL

// The surface a ray hit on traced foliage, shared by its any hit (alpha cutout) and closest hit (lighting) shaders. The
// foliage BLAS holds one geometry per traced submission, each a non-indexed triangle list of world-space vertices.
#include "../foliage/FoliageVertex.glsl"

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

layout(binding = 2, set = 0) uniform RayTracingCamera {
  mat4 viewInverse;
  mat4 projInverse;
  mat4 projection;
  vec3 position;
  float nearPlane;
  float farPlane;
  uint cullMask;
} rtCamera;

struct FoliageSurface {
  vec3 position;
  vec4 color;
};

FoliageSurface foliageSurface(vec2 barycentrics)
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

  // A mip level from a ray cone: the pixel's spread over the hit distance against the triangle's texels per unit of
  // world area. Unlike volume.rchit it is not widened at grazing angles, since raster samples the leaves with
  // anisotropic filtering, which takes its mip from the footprint's short axis.
  const uint textureIndex = geometry.textureIndex;
  const vec2 textureExtent = vec2(max(textureSize(textures[nonuniformEXT(textureIndex)], 0), ivec2(1)));

  const vec3 worldCross = cross(p1 - p0, p2 - p0);
  const vec2 texelEdge1 = (t1 - t0) * textureExtent;
  const vec2 texelEdge2 = (t2 - t0) * textureExtent;
  const float worldArea = max(length(worldCross), 1e-12);
  const float texelArea = abs(texelEdge1.x * texelEdge2.y - texelEdge1.y * texelEdge2.x);

  const float spread = 2.0 / (abs(rtCamera.projection[1][1]) * float(gl_LaunchSizeEXT.y));
  const float footprint = gl_HitTEXT * spread;
  const float lod = log2(max(footprint * sqrt(texelArea / worldArea), 1e-6));

  surface.color = textureLod(textures[nonuniformEXT(textureIndex)], texCoord, lod);

  return surface;
}

#endif
