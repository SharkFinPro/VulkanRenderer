#version 450
#extension GL_GOOGLE_include_directive : require
#include "Swordfern.glsl"

layout(set = 0, binding = 0) uniform Transform {
  mat4 vp;
} transform;

layout(push_constant) uniform PushConstants {
  SwordfernParams fern;
};

layout(location = 0) out vec2 fragTexCoord;
layout(location = 1) out vec3 fragPos;

// One instance per frond, each drawn as a triangle strip
void main()
{
  const FoliagePoint point = swordfernPoint(fern, gl_VertexIndex, gl_InstanceIndex);

  fragTexCoord = point.texCoord;
  fragPos = point.worldPosition;

  gl_Position = transform.vp * vec4(point.worldPosition, 1.0);
}
