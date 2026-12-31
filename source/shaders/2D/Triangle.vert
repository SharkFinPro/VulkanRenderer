#version 450
#extension GL_GOOGLE_include_directive : require
#include "Instance2D.glsl"

layout(location = 0) flat out vec4 fragColor;

void main()
{
  vec2 corners[3] = vec2[](inBounds.xy, inBounds.zw, inUV.xy);

  gl_Position = toClip(corners[gl_VertexIndex]);
  fragColor = instanceColor();
}
