#version 450
#extension GL_GOOGLE_include_directive : require
#include "../common/SceneData.glsl"
#include "../common/VelocityData.glsl"

// The G-buffer pass for volume surface chunks, which share their surface's table slot

layout(location = 0) in vec3 inPosition;
layout(location = 1) in vec3 inNormal;
layout(location = 2) in uvec4 inMaterials;
layout(location = 3) in vec4 inWeights;

layout(location = 0) out vec4 currentClip;
layout(location = 1) out vec4 previousClip;
layout(location = 2) out vec3 fragPos;
layout(location = 3) out vec3 fragNormal;
layout(location = 4) flat out uvec4 fragMaterials;
layout(location = 5) out vec4 fragWeights;

void main()
{
  const uint object = objectSlot();
  const vec4 position = vec4(inPosition, 1.0);

  currentClip = velocityCamera.viewProjection * (objects[object].model * position);
  previousClip = velocityCamera.previousViewProjection * (previousModels[object] * position);
  fragPos = vec3(objects[object].model * position);
  fragNormal = mat3(objects[object].normalMatrix) * inNormal;
  fragMaterials = inMaterials;
  fragWeights = inWeights;

  // As VolumeSurface.vert computes it, so the depths agree with the scene pass's
  gl_Position = scene.proj * scene.view * objects[object].model * vec4(inPosition, 1.0);
}
