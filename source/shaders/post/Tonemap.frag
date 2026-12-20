#version 450

layout(set = 0, binding = 0) uniform sampler2D sceneImage;

layout(location = 0) out vec4 outColor;

void main()
{
  // Maps the color as an 8-bit target stores it: NaN as 0, the rest clamped to [0,1]
  vec4 color = texelFetch(sceneImage, ivec2(gl_FragCoord.xy), 0);
  outColor = clamp(mix(color, vec4(0.0), isnan(color)), 0.0, 1.0);
}
