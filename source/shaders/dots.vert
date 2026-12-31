#version 450
#extension GL_GOOGLE_include_directive : require
#include "common/SceneColor.glsl"

layout(location = 0) in vec2 inPosition;
layout(location = 1) in vec4 inColor;

layout(location = 0) out vec3 fragColor;

layout(push_constant) uniform PushConstants {
  float pixelScale;
};

void main()
{
  gl_PointSize = max(14.0 * pixelScale, 1.0);
  gl_Position = vec4(inPosition.xy, 0.9, 1.0);
  fragColor = sceneColor(inColor.rgb);
}