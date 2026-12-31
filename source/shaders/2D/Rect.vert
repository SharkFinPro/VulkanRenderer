#version 450
#extension GL_GOOGLE_include_directive : require
#include "Instance2D.glsl"

layout(location = 0) flat out vec4 fragColor;

void main()
{
  gl_Position = toClip(inBounds.xy + stripCorner() * inBounds.zw);
  fragColor = instanceColor();
}
