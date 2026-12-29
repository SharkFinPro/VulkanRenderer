#include "TextureTransform.glsl"

// Scene set (set 0): the per-frame object table, draw slots and camera, shared by every object pipeline. A draw's first
// instance indexes drawSlots, whose entry is the object's slot in the table, so one instanced draw covers several
// objects. Vertex shaders get their object's slot with objectSlot(); later stages receive it as a flat varying.
// Keep ObjectData in step with the C++ struct in ObjectTable.h (144 bytes).
struct ObjectData {
  mat4 model;
  mat3 normalMatrix; // transpose(inverse(mat3(model)))
  vec4 textureTransform; // For transformTextureCoord: the object's texture scale and offset
  uint pickId;       // 1-based picking id, or 0 when the submission is not pickable
  float reflectivity; // The object's, which only the ray traced views' G-buffer reads
  uint flags;        // Per-object bits (objectMirroredFlag) and objectLodError
  float alphaCutoff; // Cut-out shaders discard texels with less alpha
};

// The model matrix mirrors the object; set for two-sided objects only
const uint objectMirroredFlag = 1u;

layout(std430, set = 0, binding = 0) readonly buffer ObjectTable {
  ObjectData objects[];
};

// How far the level of detail drawn may be from the model itself, in world units: a half float in the flags' high bits
float objectLodError(const uint object)
{
  return unpackHalf2x16(objects[object].flags).y;
}

layout(std430, set = 0, binding = 2) readonly buffer DrawSlots {
  uint drawSlots[];
};

// A macro rather than a function, so including this in a stage without gl_InstanceIndex still compiles.
#define objectSlot() drawSlots[gl_InstanceIndex]

layout(std140, set = 0, binding = 1) uniform SceneCamera {
  mat4 view;
  mat4 proj;
} scene;
