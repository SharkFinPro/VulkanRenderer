// Shared by Particle.comp, Particle.vert and Particle.frag. Mirrored in C++ by
// components/assets/particleSystems/ParticleParams.h (the particleParams check reads this file).
#ifndef PARTICLE_PARAMS_GLSL
#define PARTICLE_PARAMS_GLSL

#define PARTICLE_MAX_KEYS 8
#define PARTICLE_MAX_EXCLUSIONS 16
#define PARTICLE_GROUP_SIZE 256

#define PARTICLE_PASS_UPDATE 0u
#define PARTICLE_PASS_SPAWN 1u

#define PARTICLE_FLAG_CLEAR 1u
#define PARTICLE_FLAG_SURFACE_ONLY 2u
#define PARTICLE_FLAG_RANDOM_DIRECTION 4u
#define PARTICLE_FLAG_LOCAL_SPACE 8u
#define PARTICLE_FLAG_CONVERT_SPACE 16u
#define PARTICLE_FLAG_TEXTURED 32u
#define PARTICLE_FLAG_SORTED 64u

#define PARTICLE_SORT_MODE_BUILD 0u
#define PARTICLE_SORT_MODE_LOCAL 1u
#define PARTICLE_SORT_MODE_GLOBAL 2u
#define PARTICLE_SORT_MODE_MERGE 3u
#define PARTICLE_SORT_BLOCK 512
#define PARTICLE_SORT_DEAD_KEY 0xFFFFFFFFu

#define PARTICLE_FACING_CAMERA 0u
#define PARTICLE_FACING_VELOCITY 1u
#define PARTICLE_FACING_HORIZONTAL 2u

#define PARTICLE_CATCH_UP_RATE 120.0
#define PARTICLE_CATCH_UP_MAX_STEPS 32u

// Noise is sampled within this many cells of the origin, so a lattice cell always fits an int
#define PARTICLE_NOISE_LIMIT 1.0e9

#define PARTICLE_SHAPE_POINT 0u
#define PARTICLE_SHAPE_SPHERE 1u
#define PARTICLE_SHAPE_CONE 2u
#define PARTICLE_SHAPE_BOX 3u

// size, rotation and angularVelocity are in sizeRotationSpin; w is a per-particle random number in 0..1
struct Particle {
  vec4 positionAge;
  vec4 velocityLifetime;
  vec4 sizeRotationSpin;
};

// The first four members are the step's indirect draw; instanceCount counts the live particles
struct ParticleCounters {
  uint vertexCount;
  uint instanceCount;
  uint firstVertex;
  uint firstInstance;
  uint deadCount;
  uint spawnTaken;
  uint reserved0;
  uint reserved1;
};

layout(set = 0, binding = 0) uniform ParticleParams {
  mat4 model;
  vec4 colorKeys[PARTICLE_MAX_KEYS];
  vec4 colorTimes[2];
  vec4 sizeValues[2];
  vec4 sizeTimes[2];
  vec4 speedValues[2];
  vec4 speedTimes[2];
  vec4 lifetimeSpeed;
  vec4 sizeRotation;
  vec4 spinDragCone;
  vec4 forceGravity;
  vec4 boxRadius;
  vec4 timing;
  uvec4 spawn;
  uvec4 options;
  vec4 noise;
  mat4 convert;
  vec4 sprite;
  vec4 facing;
  mat4 exclusions[PARTICLE_MAX_EXCLUSIONS];
} params;

bool hasFlag(uint flag)
{
  return (params.options.y & flag) != 0u;
}

float keyTime(vec4 times[2], uint i)
{
  return times[i >> 2][i & 3u];
}

// The last key at or before t, or -1 when t is before the first
int lastKeyAtOrBefore(vec4 times[2], uint count, float t)
{
  int last = -1;

  for (uint i = 0u; i < count; ++i)
  {
    if (keyTime(times, i) <= t)
    {
      last = int(i);
    }
  }

  return last;
}

float blendFactor(float t0, float t1, float t)
{
  return t1 > t0 ? (t - t0) / (t1 - t0) : 0.0;
}

// Piecewise linear by key time, clamped outside the first and last key; 1 without keys.
// Of keys with equal times the later one counts at and after that time.
float evaluateCurve(vec4 values[2], vec4 times[2], uint count, float t)
{
  if (count == 0u)
  {
    return 1.0;
  }

  int last = lastKeyAtOrBefore(times, count, t);

  if (last < 0)
  {
    return values[0].x;
  }

  uint a = uint(last);

  if (a + 1u >= count)
  {
    return values[a >> 2][a & 3u];
  }

  uint b = a + 1u;
  float va = values[a >> 2][a & 3u];
  float vb = values[b >> 2][b & 3u];

  return mix(va, vb, blendFactor(keyTime(times, a), keyTime(times, b), t));
}

// Opaque white without keys
vec4 evaluateGradient(float t)
{
  uint count = params.options.w & 0xFFu;

  if (count == 0u)
  {
    return vec4(1.0);
  }

  int last = lastKeyAtOrBefore(params.colorTimes, count, t);

  if (last < 0)
  {
    return params.colorKeys[0];
  }

  uint a = uint(last);

  if (a + 1u >= count)
  {
    return params.colorKeys[a];
  }

  uint b = a + 1u;

  return mix(params.colorKeys[a], params.colorKeys[b],
             blendFactor(keyTime(params.colorTimes, a), keyTime(params.colorTimes, b), t));
}

float evaluateSizeCurve(float t)
{
  return evaluateCurve(params.sizeValues, params.sizeTimes, (params.options.w >> 8) & 0xFFu, t);
}

float evaluateSpeedCurve(float t)
{
  return evaluateCurve(params.speedValues, params.speedTimes, (params.options.w >> 16) & 0xFFu, t);
}

uint pcg(uint v)
{
  uint state = v * 747796405u + 2891336453u;
  uint word = ((state >> ((state >> 28u) + 4u)) ^ state) * 277803737u;

  return (word >> 22u) ^ word;
}

// Uniform in [0, 1)
float random01(inout uint state)
{
  state = pcg(state);

  return float(state >> 8) * (1.0 / 16777216.0);
}

// Mirrors particleFlipbookFrame in ParticleParams.h
uint flipbookFrame(float age, float lifetime)
{
  uint count = uint(params.sprite.x) * uint(params.sprite.y);
  float rate = params.sprite.z;

  if (count <= 1u)
  {
    return 0u;
  }

  float frames = float(count);

  if (rate > 0.0)
  {
    return uint(mod(floor(max(age, 0.0) * rate), frames));
  }

  if (!(lifetime > 0.0))
  {
    return 0u;
  }

  return uint(min(floor(clamp(age / lifetime, 0.0, 1.0) * frames), frames - 1.0));
}

// Mirrors particleSpriteUv in ParticleParams.h
vec2 spriteUv(vec2 corner, uint frame)
{
  uint columns = uint(params.sprite.x);
  uint rows = uint(params.sprite.y);

  return vec2((0.5 + 0.5 * corner.x + float(frame % columns)) / float(columns),
              (0.5 - 0.5 * corner.y + float(frame / columns)) / float(rows));
}

// Mirrors particleFlipbookCell in ParticleParams.h
vec4 flipbookCell(uint frame)
{
  uint columns = uint(params.sprite.x);
  uint rows = uint(params.sprite.y);
  float column = float(frame % columns);
  float row = float(frame / columns);

  return vec4(column / float(columns), row / float(rows), (column + 1.0) / float(columns), (row + 1.0) / float(rows));
}

// Mirrors particleFlipbookMaxLod in ParticleParams.h
float flipbookMaxLod(vec2 textureSize)
{
  uint cellSide = uint(min(textureSize.x / params.sprite.x, textureSize.y / params.sprite.y));

  if (cellSide < 2u)
  {
    return 0.0;
  }

  return float(findMSB(cellSide) - 1);
}

float insideCell(float value, float low, float high, float inset)
{
  if (inset >= 0.5 * (high - low))
  {
    return 0.5 * (low + high);
  }

  return clamp(value, low + inset, high - inset);
}

// Mirrors particleFlipbookUv in ParticleParams.h
vec2 flipbookUv(vec2 uv, vec4 cell, vec2 levelSize)
{
  vec2 inset = 0.5 / levelSize;

  return vec2(insideCell(uv.x, cell.x, cell.z, inset.x), insideCell(uv.y, cell.y, cell.w, inset.y));
}

// Mirrors particleCornerViewPosition in ParticleParams.h; center and velocity are in world space
vec3 cornerViewPosition(mat4 view, vec3 center, vec3 velocity, float size, float rotation, vec2 corner)
{
  uint mode = uint(params.facing.x);
  vec3 viewCenter = (view * vec4(center, 1.0)).xyz;
  float c = cos(rotation);
  float s = sin(rotation);
  vec2 rotated = vec2(c * corner.x - s * corner.y, s * corner.x + c * corner.y);

  if (mode == PARTICLE_FACING_HORIZONTAL)
  {
    return (view * vec4(center + vec3(rotated.x, 0.0, rotated.y) * size * 0.5, 1.0)).xyz;
  }

  vec2 direction = (mat3(view) * velocity).xy;

  if (mode == PARTICLE_FACING_VELOCITY && length(direction) >= 1e-6)
  {
    vec2 axis = normalize(direction);
    vec2 side = vec2(axis.y, -axis.x);
    float halfLength = 0.5 * (size + length(velocity) * params.facing.y);

    return viewCenter + vec3(side * corner.x * (0.5 * size) + axis * corner.y * halfLength, 0.0);
  }

  return viewCenter + vec3(rotated * size * 0.5, 0.0);
}

// Mirrors particleSortKey in ParticleParams.h: ascending keys run from the farthest (most negative) depth to the nearest
uint particleSortKey(float viewDepth)
{
  if (isnan(viewDepth))
  {
    return PARTICLE_SORT_DEAD_KEY - 1u;
  }

  uint bits = floatBitsToUint(viewDepth);

  bits = bits == 0x80000000u ? 0u : bits;

  return (bits & 0x80000000u) != 0u ? ~bits : bits | 0x80000000u;
}

bool isAlive(Particle p)
{
  return p.positionAge.w < p.velocityLifetime.w;
}

#endif
