#version 450

layout(set = 0, binding = 0) uniform sampler2D glyphAtlas;

layout(location = 0) flat in vec4 fragColor;
layout(location = 1) in vec2 fragUV;

layout(location = 0) out vec4 outColor;

void main()
{
  float alpha = texture(glyphAtlas, fragUV).r;

  outColor = vec4(fragColor.rgb, alpha * fragColor.a);
}
