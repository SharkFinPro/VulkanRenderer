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

// The bloom's first level, half the size of the scene image
layout(set = 2, binding = 0) uniform sampler2D bloomImage;

layout(push_constant) uniform TonemapBloom {
  uint tonemapOperator;
  uint automaticExposure;
  float exposureScale;
  float bloomIntensity;
} pc;

layout(location = 0) out vec4 outColor;

// post/Tonemap.frag with the bloom added to the exposed scene color before the operator
void main()
{
  vec4 color = texelFetch(sceneImage, ivec2(gl_FragCoord.xy), 0);

  // Uniform across the draw, so the branches cost no divergence
  color.rgb *= pc.automaticExposure != 0u ? exposure.scale : pc.exposureScale;

  vec2 uv = gl_FragCoord.xy / vec2(textureSize(sceneImage, 0));
  color.rgb += texture(bloomImage, uv).rgb * pc.bloomIntensity;

  outColor = tonemapToDisplay(pc.tonemapOperator, color);
}
