// Shared by the volumetric fog passes: the set they read (RenderTargetLayouts::getFogDescriptorSetLayout) and the math
// that renderingManager/Fog.h mirrors (headless test fog).

const float FOG_SLICES = 64.0;
const float FOG_THIN_STEP = 1e-4;
const float FOG_LIGHT_IRRADIANCE = 3.14159265;
const float FOG_DITHER_SLICES = 0.5;
const float FOG_PI = 3.14159265;

#ifndef FOG_SET
#define FOG_SET 0
#endif

layout(set = FOG_SET, binding = 0) uniform Fog {
  mat4 inverseProjection; // Unjittered; NDC to view space
  mat4 inverseView;
  vec4 albedoAnisotropy;  // Albedo, Henyey-Greenstein g
  vec4 medium;            // Density, height falloff, base height, 0
  vec4 range;             // Near and far end of the volume, dither frame, 0
  vec4 ambient;           // The sky's mean color times the ambient intensity, 0
} fog;

float fogSliceDistance(float slice)
{
  return fog.range.x * pow(fog.range.y / fog.range.x, slice / FOG_SLICES);
}

float fogDistanceSlice(float dist)
{
  float slice = FOG_SLICES * log(max(dist, fog.range.x) / fog.range.x) / log(fog.range.y / fog.range.x);

  return min(slice, FOG_SLICES);
}

float fogSampleCoordinate(float slice)
{
  return (max(slice, 1.0) - 0.5) / FOG_SLICES;
}

float fogHeightDensity(float y)
{
  return fog.medium.x * exp(-fog.medium.y * max(y - fog.medium.z, 0.0));
}

float henyeyGreenstein(float cosTheta, float g)
{
  float base = 1.0 + g * g - 2.0 * g * cosTheta;

  return (1.0 - g * g) / (4.0 * FOG_PI * base * sqrt(base));
}

// The unit view space direction through a point of the image, uv from its top left
vec3 fogViewDirection(vec2 uv)
{
  vec4 target = fog.inverseProjection * vec4(uv * 2.0 - 1.0, 1.0, 1.0);

  return normalize(target.xyz / target.w);
}
