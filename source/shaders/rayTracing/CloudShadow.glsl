#ifndef VKE_CLOUD_SHADOW_GLSL
#define VKE_CLOUD_SHADOW_GLSL

// How much of a light the cloud lets through to a point, for every receiver and kind of light, shared with the
// cloudMarch check (GLSL and GLM subset). The includer declares the cloud block (enabled, translation, scale) and
// cloudDensityAt, and includes CloudMarch.glsl, first.

// Each step is four octaves of noise, for every light at every pixel under the cloud
const int cloudShadowSteps = 8;

// origin is in world space, toLight a unit vector and lightDistance the way along it to the light
float cloudTransmittance(const vec3 origin, const vec3 toLight, const float lightDistance)
{
  if (cloud.enabled == 0u)
  {
    return 1.0f;
  }

  // The object space direction keeps its length, so the ray parameter stays the world distance
  const vec3 objectOrigin = (origin - cloud.translation) / cloud.scale;
  const vec3 objectDirection = toLight / cloud.scale;
  const vec2 box = cloudBoxInterval(objectOrigin, objectDirection);
  const float from = max(box.x, 0.0f);
  const float to = min(box.y, lightDistance);

  if (to <= from)
  {
    return 1.0f;
  }

  // The march samples the start of each step: half a step on, it samples the middle, far closer for so few
  const vec3 toMiddle = objectDirection * (0.5f * (box.y - box.x) / float(cloudShadowSteps));
  const float density = cloudOpticalDensity(objectOrigin + toMiddle, objectDirection, box, from, to, cloudShadowSteps);

  return 1.0f - cloudAlpha(density);
}

#endif
