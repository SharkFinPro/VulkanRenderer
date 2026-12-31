// Dithering of the 8-bit display image with triangular noise. Written in the subset GLSL and GLM share (no swizzles,
// inout, layout or resources), so the blueNoise check compiles this file as C++.
#ifndef VKE_DITHER_GLSL
#define VKE_DITHER_GLSL

// Noise from an 8-bit texel in [0, 1] as triangular noise in (-1, 1), keeping the order. The texel values are centered
// in their 256 steps, so the mean over all of them is exactly 0.
vec3 triangularNoise(vec3 uniformNoise)
{
  vec3 r = (255.0f * uniformNoise + 0.5f) / 128.0f - 1.0f;

  return sign(r) * (1.0f - sqrt(1.0f - abs(r)));
}

// color in [0, 1] plus up to one 8-bit step of noise. A full step leaves the mean after rounding at the color. Within a
// step of 0 or 1 the amplitude is the distance to that end, so the sum stays in [0, 1] and 0 and 1 stay exact.
vec3 ditherToDisplay(vec3 color, vec3 uniformNoise)
{
  vec3 amplitude = min(vec3(1.0f), min(255.0f * color, 255.0f * (1.0f - color)));

  return color + triangularNoise(uniformNoise) * amplitude / 255.0f;
}

#endif
