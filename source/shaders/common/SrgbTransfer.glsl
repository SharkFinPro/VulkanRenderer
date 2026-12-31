// The sRGB transfer functions (IEC 61966-2-1). Written in the subset GLSL and GLM share (no swizzles, inout or layout),
// so the lightingSpace check compiles this file as C++. Mirrors utilities/LightingSpace.h.
#ifndef VKE_SRGB_TRANSFER_GLSL
#define VKE_SRGB_TRANSFER_GLSL

float linearFromSrgb(float value)
{
  return value <= 0.04045f ? value / 12.92f : pow((value + 0.055f) / 1.055f, 2.4f);
}

float srgbFromLinear(float value)
{
  return value <= 0.0031308f ? value * 12.92f : 1.055f * pow(value, 1.0f / 2.4f) - 0.055f;
}

// A color above 1 is a display color times a brightness, the largest component, so it keeps its hue and grows linearly
vec3 linearFromSrgb(vec3 color)
{
  float brightness = max(1.0f, max(color.x, max(color.y, color.z)));
  vec3 unit = color / brightness;

  return brightness * vec3(linearFromSrgb(unit.x), linearFromSrgb(unit.y), linearFromSrgb(unit.z));
}

vec3 srgbFromLinear(vec3 color)
{
  return vec3(srgbFromLinear(color.x), srgbFromLinear(color.y), srgbFromLinear(color.z));
}

#endif
