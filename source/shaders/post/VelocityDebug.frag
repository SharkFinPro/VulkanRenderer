#version 450

// The velocity debug view, replacing the tonemap as the post chain's final pass. Direction is the hue (its angle in the
// image: red toward +x, the right, and a quarter turn on toward +y, down), the brightness the magnitude in pixels, as
// sqrt(pixels / fullScalePixels) up to 1. Geometry with no motion is dark grey and background (depth 1) is black, so
// the prepass's coverage shows.
layout(set = 0, binding = 0) uniform sampler2D velocityImage;
layout(set = 0, binding = 1) uniform sampler2D depthImage;

// Mirrors VelocityDebugPush in Velocity.h
layout(push_constant) uniform VelocityDebug {
  float fullScalePixels;
} pc;

layout(location = 0) out vec4 outColor;

const float TAU = 6.28318530718;
const float NO_MOTION_GREY = 0.12;

vec3 hueToRgb(float hue)
{
  return clamp(abs(fract(hue + vec3(0.0, 2.0 / 3.0, 1.0 / 3.0)) * 6.0 - 3.0) - 1.0, 0.0, 1.0);
}

void main()
{
  const ivec2 texel = ivec2(gl_FragCoord.xy);
  const vec2 pixels = texelFetch(velocityImage, texel, 0).xy * vec2(textureSize(velocityImage, 0));
  const float pixelLength = length(pixels);

  if (pixelLength <= 0.0)
  {
    outColor = vec4(vec3(texelFetch(depthImage, texel, 0).x < 1.0 ? NO_MOTION_GREY : 0.0), 1.0);
    return;
  }

  const float hue = fract(atan(pixels.y, pixels.x) / TAU);
  const float brightness = sqrt(min(pixelLength / pc.fullScalePixels, 1.0));

  outColor = vec4(hueToRgb(hue) * brightness, 1.0);
}
