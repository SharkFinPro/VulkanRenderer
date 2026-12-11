#version 450

layout(location = 0) in vec2 fragUv;
layout(location = 1) in vec4 fragColor;

layout(location = 0) out vec4 outColor;

// A soft round sprite
void main()
{
  float r = length(fragUv);

  if (r > 1.0)
  {
    discard;
  }

  float alpha = fragColor.a * (1.0 - smoothstep(0.5, 1.0, r));

  outColor = vec4(fragColor.rgb, alpha);
}
