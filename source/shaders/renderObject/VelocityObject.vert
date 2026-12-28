#version 450
#extension GL_GOOGLE_include_directive : require
#include "../common/SceneData.glsl"
#include "../common/VelocityData.glsl"

// The velocity prepass for objects placed by their model matrix alone: the standard object and the textured plane

layout(location = 0) in vec3 inPosition;
layout(location = 2) in vec2 inTexCoord;

// Clip positions from the unjittered view-projections, interpolated and divided per fragment
layout(location = 0) out vec4 currentClip;
layout(location = 1) out vec4 previousClip;
layout(location = 2) out vec2 fragTexCoord;

void main()
{
  const uint object = objectSlot();
  const vec4 position = vec4(inPosition, 1.0);

  currentClip = velocityCamera.viewProjection * (objects[object].model * position);
  previousClip = velocityCamera.previousViewProjection * (previousModels[object] * position);
  fragTexCoord = transformTextureCoord(inTexCoord, objects[object].textureTransform);

  gl_Position = scene.proj * scene.view * objects[object].model * position;
}
