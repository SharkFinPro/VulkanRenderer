#version 450
#extension GL_GOOGLE_include_directive : require
#include "Instance2D.glsl"

layout(location = 0) flat out vec4 fragColor;

// -1..1 across the bounds, before the transform, so the fragment test follows it
layout(location = 1) out vec2 fragLocal;

void main()
{
  vec2 local = stripCorner() * 2.0 - 1.0;

  gl_Position = toClip(inBounds.xy + local * inBounds.zw * 0.5);
  fragColor = instanceColor();
  fragLocal = local;
}
