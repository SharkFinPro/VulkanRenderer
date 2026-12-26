#ifndef VKE_SKY_MODEL_GLSL
#define VKE_SKY_MODEL_GLSL

// The sky's color in a direction, from a view's SkySettings. Shared with the sky check (GLSL and GLM subset). The block
// and the gradient are mirrored by SkyUniform and skyGradient in renderingManager/Sky.h.

struct SkyParams {
  vec4 zenith;    // rgb, the exponent of the horizon's falloff
  vec4 horizon;   // rgb, the stars' intensity (0 = none)
  vec4 ground;    // rgb, the share of star cells that hold a star
  vec4 disc;      // The unit direction to the disc, its radius as a chord of the unit sphere (0 = none)
  vec4 discColor; // rgb, the glow's intensity
  vec4 discGlow;  // The exponent of the glow's falloff, unused
};

// What the disc's edge fades over: this share of its radius, or for a large disc this chord, about two pixels at 1080p
// and 45 degrees
const float skyDiscEdge = 0.1f;
const float skyDiscEdgeChord = 0.0015f;

// The stars: one cell in each square of a grid on each face of a cube around the eye holds at most one. A star stays
// inside its cell, so looking at one cell is enough.
const float skyStarCells = 128.0f;
const float skyStarRadius = 0.0015f; // As a chord of the unit sphere; about two pixels across at 1080p and 45 degrees
const float skyQuarterPi = 0.78539816f;

// The horizon color fading into the zenith color above it and the ground color below it
vec3 skyGradient(const SkyParams params, const vec3 direction)
{
  // A normalized y can round to just past 1, which pow does not take
  const float horizon = pow(max(1.0f - abs(direction.y), 0.0f), params.zenith.w);

  return mix(vec3(direction.y >= 0.0f ? params.zenith : params.ground), vec3(params.horizon), horizon);
}

// Three uniform numbers in [0, 1] from three integers (pcg3d, Jarzynski and Olano 2020)
vec3 skyHash(const uvec3 seed)
{
  uvec3 v = seed * 1664525u + 1013904223u;

  v.x += v.y * v.z;
  v.y += v.z * v.x;
  v.z += v.x * v.y;
  v ^= v >> 16u;
  v.x += v.y * v.z;
  v.y += v.z * v.x;
  v.z += v.x * v.y;

  return vec3(v) / 4294967295.0f;
}

// The direction in the frame of the cube face it goes through, whose axis is z; w is the face
vec4 skyCubeFace(const vec3 direction)
{
  const vec3 size = abs(direction);

  if (size.x >= size.y && size.x >= size.z)
  {
    return vec4(direction.y, direction.z, size.x, direction.x > 0.0f ? 0.0f : 1.0f);
  }

  if (size.y >= size.z)
  {
    return vec4(direction.z, direction.x, size.y, direction.y > 0.0f ? 2.0f : 3.0f);
  }

  return vec4(direction.x, direction.y, size.z, direction.z > 0.0f ? 4.0f : 5.0f);
}

// How bright the star seen in a unit direction is, 0 where there is none. The grid is even in angle rather than on the
// face, so the stars do not crowd toward the cube's corners.
float skyStar(const vec3 direction, const float density)
{
  const vec4 face = skyCubeFace(direction);
  const vec2 grid = (atan(vec2(face.x, face.y) / face.z) / skyQuarterPi * 0.5f + 0.5f) * skyStarCells;
  const vec2 cell = clamp(floor(grid), vec2(0.0f), vec2(skyStarCells - 1.0f));
  const vec3 random = skyHash(uvec3(uint(cell.x), uint(cell.y), uint(face.w)));

  if (random.z >= density)
  {
    return 0.0f;
  }

  const vec2 center = cell + 0.25f + 0.5f * vec2(random.x, random.y);
  const vec2 onFace = tan((center / skyStarCells * 2.0f - 1.0f) * skyQuarterPi);
  const float away = length(vec3(face) - normalize(vec3(onFace.x, onFace.y, 1.0f)));

  // Few bright stars among many faint ones
  const float rank = random.z / density;
  const float brightness = 0.1f + 0.9f * rank * rank * rank * rank;

  return brightness * (1.0f - smoothstep(0.0f, skyStarRadius, away));
}

// The disc and its glow over what is behind them
vec3 skyDisc(const SkyParams params, const vec3 direction, const vec3 behind)
{
  const vec3 center = vec3(params.disc);
  const vec3 color = vec3(params.discColor);

  // The chord, since the cosine of so small an angle has few digits left
  const float away = length(direction - center);
  const float edge = min(params.disc.w * skyDiscEdge, skyDiscEdgeChord);
  const float cover = 1.0f - smoothstep(params.disc.w - edge, params.disc.w, away);
  const float glow = params.discColor.w * pow(max(dot(direction, center), 0.0f), params.discGlow.x);

  return mix(behind + color * glow, color, cover);
}

vec3 skyRadiance(const SkyParams params, const vec3 direction)
{
  const vec3 unitDirection = normalize(direction);

  vec3 color = skyGradient(params, unitDirection);

  if (params.horizon.w > 0.0f)
  {
    color += vec3(params.horizon.w * skyStar(unitDirection, params.ground.w));
  }

  if (params.disc.w > 0.0f)
  {
    color = skyDisc(params, unitDirection, color);
  }

  return color;
}

#endif
