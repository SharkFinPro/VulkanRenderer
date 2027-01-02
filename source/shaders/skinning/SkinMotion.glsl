#ifndef VKE_SKINMOTION_GLSL
#define VKE_SKINMOTION_GLSL

// Where a vertex was the frame before in its model's space, for the passes that write velocity. Include after
// SceneData.glsl. Skin.comp leaves how far it came in what Vertex otherwise pads with (Vertex::getMotionAttributes),
// which holds nothing of use in other models.

#include "SkinMotionMath.glsl"

layout(location = 3) in float inMotionX;
layout(location = 4) in float inMotionY;
layout(location = 5) in float inMotionZ;

// ObjectData::flags: the model is a posed copy of a skinned mesh, and its vertices were written for this frame
const uint objectSkinnedFlag = 4u;

vec3 previousPosition(vec3 position, uint object)
{
  const bool skinned = (objects[object].flags & objectSkinnedFlag) != 0u;

  return beforeSkinMotion(position, vec3(inMotionX, inMotionY, inMotionZ), skinned);
}

#endif
