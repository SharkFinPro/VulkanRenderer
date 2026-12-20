// What the velocity prepass's vertex shaders read besides the scene set: set 2, per frame in flight (Renderer3D). The
// previous model of an object is indexed by the object's table slot, as objects[] is. The camera block holds the
// unjittered view-projections of the current and the previous frame; keep them apart from the matrices that place
// gl_Position, so a jitter on those never reaches the velocity.
#include "Velocity.glsl"

layout(std430, set = 2, binding = 0) readonly buffer PreviousModels {
  mat4 previousModels[];
};

layout(std140, set = 2, binding = 1) uniform VelocityCamera {
  mat4 viewProjection;
  mat4 previousViewProjection;
} velocityCamera;
