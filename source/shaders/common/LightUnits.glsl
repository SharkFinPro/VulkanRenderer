// The shader side of what a light's numbers mean, defined in components/lighting/lights/LightUnits.h. Written in the
// subset GLSL and GLM share, so the lightUnits check compiles this file as C++.
#ifndef VKE_LIGHT_UNITS_GLSL
#define VKE_LIGHT_UNITS_GLSL

const float LIGHT_IRRADIANCE_PER_INTENSITY = 3.14159265f;

// The irradiance a light's diffuse (or ambient) stands for on a surface facing it. A shading model built on irradiance
// takes this: its Lambert lobe, albedo / pi, times the cosine then matches the Phong term of LightShading.glsl.
vec3 lightIrradiance(float intensity, vec3 lightColor, float attenuation)
{
  return LIGHT_IRRADIANCE_PER_INTENSITY * intensity * lightColor * attenuation;
}

#endif
