// The smoke particles' motion, used by Smoke.comp and compiled as C++ by the smokeMotion check.
// offset is the particle's position minus its system's, so a system moves alike wherever it stands.
#ifndef VKE_SMOKE_MOTION_GLSL
#define VKE_SMOKE_MOTION_GLSL

const float TTL = 8.0f;
const float PI = 3.14159265359f;
const float TWO_PI = 6.28318530718f;

vec3 smokeWind(const vec3 offset, const float ttl, const float windStrength)
{
  vec3 windDir = vec3(sin(ttl * 0.1f), 0.0f, cos(ttl * 0.3f));

  float turbulence = sin(offset.y * 0.5f + ttl) * 0.15f +
  cos(offset.x * 0.3f + ttl * 0.7f) * 0.1f;

  return windDir * windStrength + vec3(turbulence, 0.0f, turbulence);
}

vec3 smokeSpreadDirection(const vec3 offset, const float ttl)
{
  // Tested before normalizing, which turns a zero offset into NaN
  if (length(offset) < 0.0001f)
  {
    return normalize(vec3(sin(ttl * PI * 7.0f), cos(ttl * PI * 11.0f), sin(ttl * PI * 13.0f)));
  }

  return normalize(offset);
}

vec3 smokeSpreadForce(const vec3 offset, const float ttl, const float spreadFactor, const float maxSpreadDistance)
{
  float normalizedTime = ttl / TTL; // Value from 0 to 1
  float spreadStrength = min(spreadFactor * log(1.0f + 20.0f * normalizedTime), 0.5f);

  vec3 spreadForce = smokeSpreadDirection(offset, ttl) * spreadStrength;

  float distFromSource = length(offset);
  if (distFromSource > maxSpreadDistance)
  {
    spreadForce -= normalize(offset) * 0.05f * (distFromSource - maxSpreadDistance);
  }

  return spreadForce;
}

float rand(const float seed)
{
  return fract(sin(seed * 91.3458f) * 47453.5453f);
}

float randRange(const float seed, const float minVal, const float maxVal)
{
  return minVal + (maxVal - minVal) * rand(seed);
}

vec3 smokeInitialOffset(const float seed)
{
  float r = sqrt(rand(seed)) * 0.25f;
  float theta = rand(seed + 1.0f) * TWO_PI;

  float x = r * cos(theta);
  float z = r * sin(theta);

  float scaleX = randRange(seed + 2.0f, -4.0f, 4.0f);
  float scaleZ = randRange(seed + 3.0f, -4.0f, 4.0f);

  return vec3(x * scaleX, 0.0f, z * scaleZ);
}

vec3 smokeInitialVelocity(const float seed)
{
  float vx = randRange(seed + 4.0f, -0.25f, 0.25f);
  float vz = randRange(seed + 5.0f, -0.25f, 0.25f);

  float vy = randRange(seed + 6.0f, 0.75f, 2.5f);

  return vec3(vx, vy, vz);
}

#endif
