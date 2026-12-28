#version 450
#extension GL_GOOGLE_include_directive : require
#include "../common/SceneData.glsl"
#include "../common/TwoSided.glsl"

layout(location = 0) in vec3 inPosition;
layout(location = 1) in vec3 inNormal;
layout(location = 2) in vec2 inTexCoord;

layout(location = 0) out vec3 fragPos;
layout(location = 1) out vec2 fragTexCoord;
layout(location = 2) out vec3 fragNormal;
layout(location = 3) flat out uint fragObject;
// Where to sample the object's textures; fragTexCoord stays the model's own, which the dot patterns are cut in
layout(location = 4) out vec2 fragTextureCoord;

void main()
{
  const uint object = objectSlot();

  fragPos = vec3(objects[object].model * vec4(inPosition, 1.0));
  fragTexCoord = inTexCoord;
  fragNormal = twoSidedVertexNormal(mat3(objects[object].normalMatrix) * inNormal, object);
  fragObject = object;
  fragTextureCoord = transformTextureCoord(inTexCoord, objects[object].textureTransform);

  gl_Position = scene.proj * scene.view * objects[object].model * vec4(inPosition, 1.0);
}
