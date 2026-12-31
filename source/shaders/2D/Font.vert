#version 450
#extension GL_GOOGLE_include_directive : require
#include "Instance2D.glsl"

layout(location = 0) flat out vec4 fragColor;
layout(location = 1) out vec2 fragUV;

void main()
{
  vec2 corner = stripCorner();

  gl_Position = toClip(inBounds.xy + corner * inBounds.zw);
  fragColor = instanceColor();
  fragUV = mix(inUV.xy, inUV.zw, corner);
}
