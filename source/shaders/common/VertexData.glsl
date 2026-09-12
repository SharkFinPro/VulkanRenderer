// The vertex layout shared by every path that reads vertices as raw storage:
// the ray tracing hit shader and the three skinning compute passes. They read
// the same buffer, so this is the one declaration of what is in it.
//
// Must mirror vke::Vertex in components/pipelines/implementations/vertexInputs/
// Vertex.h, which static_asserts every offset below -- a mismatch shreds the
// geometry rather than producing a validation error.
//
// std430/scalar packing, 96 bytes:
//   pos 0, normal 16, texCoord 32, occlusion 40, flexResponse 44,
//   boneIds 48, boneWeights 64, tangent 80.

#ifndef VKE_VERTEX_DATA_GLSL
#define VKE_VERTEX_DATA_GLSL

struct Vertex {
  vec3 pos;
  float padding1;
  vec3 normal;
  float padding2;
  vec2 texCoord;
  // Baked ambient occlusion; 1 is fully open.
  float occlusion;
  // Signed pose response: positive on a muscle belly, negative in a skin fold.
  float flexResponse;
  uvec4 boneIds;
  vec4 boneWeights;
  // xyz tangent, w bitangent handedness.
  vec4 tangent;
};

#endif
