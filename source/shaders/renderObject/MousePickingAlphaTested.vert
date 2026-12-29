#version 450
#extension GL_GOOGLE_include_directive : require
#include "../common/SceneData.glsl"

layout(location = 0) in vec3 inPosition;
layout(location = 1) in vec3 inNormal;
layout(location = 2) in vec2 inTexCoord;

layout(location = 0) out vec2 fragTexCoord;
layout(location = 1) flat out uint pickId;
layout(location = 2) flat out float fragAlphaCutoff;
layout(location = 3) flat out uint fragObjectFlags;

void main()
{
  const uint object = objectSlot();

  fragTexCoord = transformTextureCoord(inTexCoord, objects[object].textureTransform);
  pickId = objects[object].pickId;
  fragAlphaCutoff = objects[object].alphaCutoff;
  fragObjectFlags = objects[object].flags;

  gl_Position = scene.proj * scene.view * objects[object].model * vec4(inPosition, 1.0);
}
