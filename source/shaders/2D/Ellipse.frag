#version 450

layout(location = 0) flat in vec4 fragColor;
layout(location = 1) in vec2 fragLocal;

layout(location = 0) out vec4 outColor;

void main()
{
  float radius = length(fragLocal);

  // About one pixel of ramp around the edge at any scale
  float coverage = clamp((1.0 - radius) / max(fwidth(radius), 1e-6) + 0.5, 0.0, 1.0);

  if (coverage <= 0.0)
  {
    discard;
  }

  outColor = vec4(fragColor.rgb, fragColor.a * coverage);
}
