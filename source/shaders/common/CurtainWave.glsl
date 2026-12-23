// The curtain's wave, z = amplitude * (Y0 - y) * sin(2 PI x period), and its normal, in object space. Used by the
// curtain vertex shaders through CurtainDisplacement.glsl and compiled as C++ by the curtainNormals check.
#ifndef VKE_CURTAIN_WAVE_GLSL
#define VKE_CURTAIN_WAVE_GLSL

const float PI = 3.14f;
const float Y0 = 5.0f;

float curtainWave(const vec3 position, const float amplitude, const float period)
{
  return amplitude * (Y0 - position.y) * sin(2.0f * PI * position.x * period);
}

vec3 curtainNormal(const vec3 position, const float amplitude, const float period)
{
  const float phase = 2.0f * PI * position.x * period;

  const float dzdx = amplitude * (Y0 - position.y) * (2.0f * PI * period) * cos(phase);
  const float dzdy = -amplitude * sin(phase);

  return normalize(cross(vec3(1.0f, 0.0f, dzdx), vec3(0.0f, 1.0f, dzdy)));
}

#endif
