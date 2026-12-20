#version 450
#extension GL_GOOGLE_include_directive : require
#include "../common/SceneData.glsl"
#include "../common/CurtainDisplacement.glsl"
#include "../common/VelocityData.glsl"

// The velocity prepass for curtains: Curtain.vert's displacement, under the current and the previous model

layout(location = 0) in vec3 inPosition;

layout(location = 0) out vec4 currentClip;
layout(location = 1) out vec4 previousClip;

void main()
{
  const uint object = objectSlot();
  const vec4 position = vec4(curtainPosition(inPosition), 1.0);

  currentClip = velocityCamera.viewProjection * (objects[object].model * position);
  previousClip = velocityCamera.previousViewProjection * (previousModels[object] * position);

  gl_Position = scene.proj * scene.view * objects[object].model * position;
}
