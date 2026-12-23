#version 450
#extension GL_GOOGLE_include_directive : require
#include "../common/SceneData.glsl"
#include "../common/CurtainDisplacement.glsl"

layout(location = 0) in vec3 inPosition;
layout(location = 1) in vec3 inNormal;
layout(location = 2) in vec2 inTexCoord;

layout(location = 0) out vec3 fragPos;
layout(location = 1) out vec2 fragTexCoord;
layout(location = 2) out vec3 fragNormal;
layout(location = 3) flat out uint fragObject;

void main()
{
  const uint object = objectSlot();

  const vec3 pos = curtainPosition(inPosition);
  gl_Position = scene.proj * scene.view * objects[object].model * vec4(pos, 1.0);

  // Object space; the fragment shaders move it to world space
  fragNormal = curtainNormal(pos, pc.amplitude, pc.period);

  fragPos = vec3(objects[object].model * vec4(pos, 1.0));
  fragTexCoord = inTexCoord;
  fragObject = object;
}
