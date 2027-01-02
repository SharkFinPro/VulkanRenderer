#ifndef VKE_SKINSHAPES_GLSL
#define VKE_SKINSHAPES_GLSL

// What the shape keys add to a vertex before its joints move it, as shapeVertex in RigShapes.cpp does it. In the subset
// GLSL and GLM share: the riggedModelImport check compiles it as C++ and compares the two.

// Mirrors ShapeDelta in RiggedModelFile.h: 32 bytes
struct ShapeDelta {
  vec3 position;
  uint shape;
  vec3 normal;
  float padding;
};

struct ShapeSum {
  vec3 position;
  vec3 normal;
};

// For who includes this to define. A vertex's deltas go from its first to the next vertex's.
uint firstShapeDelta(uint vertex);
ShapeDelta shapeDelta(uint index);
float shapeWeight(uint shape);

ShapeSum sumShapes(uint vertex)
{
  ShapeSum sum;
  sum.position = vec3(0.0);
  sum.normal = vec3(0.0);

  const uint end = firstShapeDelta(vertex + 1u);

  for (uint i = firstShapeDelta(vertex); i < end; ++i)
  {
    const ShapeDelta delta = shapeDelta(i);
    const float weight = shapeWeight(delta.shape);

    sum.position += delta.position * weight;
    sum.normal += delta.normal * weight;
  }

  return sum;
}

#endif
