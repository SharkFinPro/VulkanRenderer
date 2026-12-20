#version 450
#extension GL_GOOGLE_include_directive : require
#include "Tonemap.glsl"

layout(set = 0, binding = 0) uniform sampler2D sceneImage;

// The exposure the average pass wrote; read only when pc.automaticExposure is set
layout(std430, set = 1, binding = 2) readonly buffer Exposure {
  float adaptedLogLuminance;
  float scale;
  uint initialized;
} exposure;

layout(push_constant) uniform Tonemap {
  uint tonemapOperator;
  uint automaticExposure;
  float exposureScale;
} pc;

layout(location = 0) out vec4 outColor;

void main()
{
  vec4 color = texelFetch(sceneImage, ivec2(gl_FragCoord.xy), 0);

  // Uniform across the draw, so the branches cost no divergence
  color.rgb *= pc.automaticExposure != 0u ? exposure.scale : pc.exposureScale;

  // Maps the color as an 8-bit target stores it: NaN as 0, the rest clamped to [0,1]
  color = mix(color, vec4(0.0), isnan(color));
  outColor = vec4(tonemap(pc.tonemapOperator, color.rgb), clamp(color.a, 0.0, 1.0));
}
