#version 450
#extension GL_GOOGLE_include_directive : require
#include "../common/SceneData.glsl"

// Shadow.vert for cut-out casters, which carries what ShadowAlphaCutout.frag samples and tests

layout(push_constant) uniform PushConstants {
  mat4 lightViewProj;
} pc;

layout(location = 0) in vec3 inPosition;
layout(location = 2) in vec2 inTexCoord;

layout(location = 0) out vec2 fragTexCoord;
layout(location = 1) flat out float fragAlphaCutoff;

void main()
{
  const uint object = objectSlot();

  fragTexCoord = transformTextureCoord(inTexCoord, objects[object].textureTransform);
  fragAlphaCutoff = objects[object].alphaCutoff;

  // As Shadow.vert computes it
  gl_Position = pc.lightViewProj * (objects[object].model * vec4(inPosition, 1.0));
}
