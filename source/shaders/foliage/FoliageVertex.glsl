#ifndef VKE_FOLIAGE_VERTEX_GLSL
#define VKE_FOLIAGE_VERTEX_GLSL

// One corner of a traced foliage triangle, in world space, written by the generator compute shaders and read by the
// foliage hit shaders. Mirrors FoliageVertex in FoliageLayout.h, spelled out in scalars so std430 packs it in 20 bytes.
struct FoliageVertex {
  float px, py, pz;
  float u, v;
};

// The frame's foliage vertex buffer. Only scalars are read through it, so 4-byte alignment is all it needs.
layout(buffer_reference, std430, buffer_reference_align = 4) buffer FoliageVertexRef {
  FoliageVertex vertices[];
};

#endif
