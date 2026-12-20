#version 450

layout(set = 0, binding = 0) uniform sampler2D sceneImage;

layout(location = 0) out vec4 outColor;

void main()
{
  // Clamps as the 8-bit display target would
  outColor = clamp(texelFetch(sceneImage, ivec2(gl_FragCoord.xy), 0), 0.0, 1.0);
}
