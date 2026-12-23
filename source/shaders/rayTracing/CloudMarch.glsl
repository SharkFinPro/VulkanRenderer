#ifndef VKE_CLOUD_MARCH_GLSL
#define VKE_CLOUD_MARCH_GLSL

// The cloud march, in object space, shared with the cloudMarch check (GLSL and GLM subset). t is the ray parameter of
// the object-space ray, which is the world distance when the world direction is a unit vector. The includer declares
// float cloudDensityAt(const vec3 position) first.

// A zero direction component is nudged off it, so a ray along a face gives no NaN (0 / 0)
const float cloudMinimumDirection = 1e-12f;

float cloudNonZero(const float d)
{
  return abs(d) < cloudMinimumDirection ? cloudMinimumDirection : d;
}

// Entry and exit of the box -1..1 along the ray; the entry is past the exit when the ray's line misses it
vec2 cloudBoxInterval(const vec3 origin, const vec3 direction)
{
  const vec3 safe = vec3(cloudNonZero(direction.x), cloudNonZero(direction.y), cloudNonZero(direction.z));
  const vec3 t0 = (vec3(-1.0f) - origin) / safe;
  const vec3 t1 = (vec3(1.0f) - origin) / safe;
  const vec3 entries = min(t0, t1);
  const vec3 exits = max(t0, t1);

  return vec2(max(max(entries.x, entries.y), entries.z), min(min(exits.x, exits.y), exits.z));
}

int cloudStepCount(const float chord)
{
  return int(clamp(chord / 0.1f, 16.0f, 150.0f));
}

// The average density over the box's whole chord, counting only what lies between from and to. The steps are anchored
// to the chord and weighted by the part of each inside that range, so moving either end changes the result smoothly.
float cloudOpticalDensity(const vec3 origin, const vec3 direction, const vec2 box, const float from, const float to,
                          const int steps)
{
  const float size = (box.y - box.x) / float(steps);

  if (size <= 0.0f || to <= from)
  {
    return 0.0f;
  }

  const int first = int(clamp(floor((from - box.x) / size), 0.0f, float(steps)));
  const int last = int(clamp(ceil((to - box.x) / size), 0.0f, float(steps)));

  float total = 0.0f;

  for (int i = first; i < last; i++)
  {
    const float start = box.x + float(i) * size;
    const float weight = clamp((min(to, start + size) - max(from, start)) / size, 0.0f, 1.0f);

    total += cloudDensityAt(origin + direction * start) * weight;
  }

  return total / float(steps);
}

float cloudAlpha(const float density)
{
  return clamp(density * 3.0f, 0.0f, 1.0f);
}

float cloudBrightness(const float density)
{
  return 1.0f - density / 2.0f;
}

#endif
