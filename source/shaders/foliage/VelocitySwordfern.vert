#version 450
#extension GL_GOOGLE_include_directive : require
#include "Swordfern.glsl"
#include "../common/VelocityData.glsl"

layout(set = 0, binding = 0) uniform Transform {
  mat4 vp;
} transform;

// Swordfern.vert's block, then the foliage time of the previous frame
layout(push_constant) uniform PushConstants {
  SwordfernParams fern;
  float previousTime;
};

layout(location = 0) out vec2 fragTexCoord;
layout(location = 1) out vec4 currentClip;
layout(location = 2) out vec4 previousClip;

// One instance per frond, each drawn as a triangle strip, posed at the current time and at the previous one so the
// sway shows as motion
void main()
{
  const FoliagePoint point = swordfernPoint(fern, gl_VertexIndex, gl_InstanceIndex);

  SwordfernParams before = fern;
  before.time = previousTime;

  const FoliagePoint previousPoint = swordfernPoint(before, gl_VertexIndex, gl_InstanceIndex);

  fragTexCoord = point.texCoord;
  currentClip = velocityCamera.viewProjection * vec4(point.worldPosition, 1.0);
  previousClip = velocityCamera.previousViewProjection * vec4(previousPoint.worldPosition, 1.0);

  gl_Position = transform.vp * vec4(point.worldPosition, 1.0);
}
