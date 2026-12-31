#ifndef VKE_PARTICLEPARAMS_H
#define VKE_PARTICLEPARAMS_H

#include "ParticleEmitterDescription.h"
#include "ParticleExclusion.h"
#include "utilities/LightingSpace.h"

#include <glm/ext/vector_uint4.hpp>
#include <glm/mat4x4.hpp>
#include <glm/vec2.hpp>
#include <glm/vec3.hpp>
#include <glm/vec4.hpp>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

// Engine-independent: the parameters a particle system's shaders read and the pure logic around them, so a headless
// check can compile this. The GLSL mirror is shaders/particles/ParticleParams.glsl, which the check reads.
namespace vke {
  inline constexpr uint32_t PARTICLE_GROUP_SIZE = 256; // the compute shader's local_size_x
  inline constexpr uint32_t PARTICLE_BYTES = 48; // one particle in the simulation buffer: three vec4
  inline constexpr uint32_t PARTICLE_FLAG_CLEAR = 1u; // every particle is dead before this step
  inline constexpr uint32_t PARTICLE_FLAG_SURFACE_ONLY = 2u;
  inline constexpr uint32_t PARTICLE_FLAG_RANDOM_DIRECTION = 4u;
  inline constexpr uint32_t PARTICLE_FLAG_LOCAL_SPACE = 8u;
  inline constexpr uint32_t PARTICLE_FLAG_CONVERT_SPACE = 16u; // live particles move by ParticleParams::convert first
  inline constexpr uint32_t PARTICLE_FLAG_TEXTURED = 32u; // the draw samples the sprite texture
  inline constexpr uint32_t PARTICLE_FLAG_SORTED = 64u; // the draw reads the view's sorted list (alpha blended systems)
  inline constexpr float PARTICLE_GRAVITY = 9.81f;
  inline constexpr uint32_t PARTICLE_QUAD_VERTICES = 6; // one quad per live particle
  inline constexpr uint32_t PARTICLE_FACING_CAMERA = 0;
  inline constexpr uint32_t PARTICLE_FACING_VELOCITY = 1;
  inline constexpr uint32_t PARTICLE_FACING_HORIZONTAL = 2;
  // The compute shader's push constant: the update pass advances every slot and lists the dead and the live ones; the
  // spawn pass then fills dead slots
  inline constexpr uint32_t PARTICLE_PASS_UPDATE = 0;
  inline constexpr uint32_t PARTICLE_PASS_SPAWN = 1;

  // The sort shader's modes (a push constant), its entries and its shared block. An entry is a uvec2 of key and particle
  // slot, and the sorted list is ascending by key, so the farthest live particle comes first and dead ones last.
  inline constexpr uint32_t PARTICLE_SORT_MODE_BUILD = 0;  // writes the keys of every entry
  inline constexpr uint32_t PARTICLE_SORT_MODE_LOCAL = 1;  // sorts each block of PARTICLE_SORT_BLOCK entries
  inline constexpr uint32_t PARTICLE_SORT_MODE_GLOBAL = 2; // one compare-exchange step across blocks
  inline constexpr uint32_t PARTICLE_SORT_MODE_MERGE = 3;  // the steps of a merge that stay within a block
  inline constexpr uint32_t PARTICLE_SORT_BLOCK = 512;     // twice PARTICLE_GROUP_SIZE: two entries a thread

  static_assert(PARTICLE_SORT_BLOCK == 2 * PARTICLE_GROUP_SIZE, "the sort shader moves two entries a thread");
  inline constexpr uint32_t PARTICLE_SORT_ENTRY_BYTES = 8;
  inline constexpr uint32_t PARTICLE_SORT_DEAD_KEY = 0xFFFFFFFFu; // past every live key, which stay below it

  // std140 mirror of the ParticleParams block; only vec4, uvec4 and mat4 members, so there is no padding.
  struct ParticleParams {
    glm::mat4 model; // spawn transform in world space; draw transform in local space
    glm::vec4 colorKeys[MAX_PARTICLE_CURVE_KEYS];
    glm::vec4 colorTimes[2]; // 8 key times, 4 per vec4
    glm::vec4 sizeValues[2];
    glm::vec4 sizeTimes[2];
    glm::vec4 speedValues[2];
    glm::vec4 speedTimes[2];
    glm::vec4 lifetimeSpeed; // lifetime min, max, speed min, max
    glm::vec4 sizeRotation;  // size min, max, rotation min, max
    glm::vec4 spinDragCone;  // angularVelocity min, max, drag, coneAngle
    glm::vec4 forceGravity;  // constantForce xyz, w = -PARTICLE_GRAVITY * gravityMultiplier (y acceleration)
    glm::vec4 boxRadius;     // boxSize xyz, radius
    glm::vec4 timing;        // x seconds this step, y spawn window, zw 0
    glm::uvec4 spawn;        // capacity, spawnCount, seed, exclusion count
    glm::uvec4 options;      // shape, flags, generation, key counts (color | size << 8 | speed << 16)
    glm::vec4 noise;         // noiseStrength, noiseFrequency, 0, 0
    glm::mat4 convert;       // from the live particles' simulation space to this step's (PARTICLE_FLAG_CONVERT_SPACE)
    glm::vec4 sprite;        // flipbook columns, rows, frameRate, 0
    glm::vec4 facing;        // facing mode, velocityStretch, 0, 0
    // From this step's simulation space to each exclusion volume's unit box; only spawn.w of them are written
    glm::mat4 exclusions[MAX_PARTICLE_EXCLUSION_VOLUMES];
  };

  static_assert(sizeof(ParticleParams) == 1616);
  static_assert(offsetof(ParticleParams, model) == 0);
  static_assert(offsetof(ParticleParams, colorKeys) == 64);
  static_assert(offsetof(ParticleParams, colorTimes) == 192);
  static_assert(offsetof(ParticleParams, sizeValues) == 224);
  static_assert(offsetof(ParticleParams, sizeTimes) == 256);
  static_assert(offsetof(ParticleParams, speedValues) == 288);
  static_assert(offsetof(ParticleParams, speedTimes) == 320);
  static_assert(offsetof(ParticleParams, lifetimeSpeed) == 352);
  static_assert(offsetof(ParticleParams, sizeRotation) == 368);
  static_assert(offsetof(ParticleParams, spinDragCone) == 384);
  static_assert(offsetof(ParticleParams, forceGravity) == 400);
  static_assert(offsetof(ParticleParams, boxRadius) == 416);
  static_assert(offsetof(ParticleParams, timing) == 432);
  static_assert(offsetof(ParticleParams, spawn) == 448);
  static_assert(offsetof(ParticleParams, options) == 464);
  static_assert(offsetof(ParticleParams, noise) == 480);
  static_assert(offsetof(ParticleParams, convert) == 496);
  static_assert(offsetof(ParticleParams, sprite) == 560);
  static_assert(offsetof(ParticleParams, facing) == 576);
  static_assert(offsetof(ParticleParams, exclusions) == 592);

  // std430 mirror of the shader's ParticleCounters, one per frame slot in host-visible memory. The first four members
  // are the step's indirect draw (VkDrawIndirectCommand); instanceCount is the number of live particles, copied after
  // the step into a readback buffer as the alive count. The host resets it to PARTICLE_COUNTERS_RESET before the step
  // and never reads it, since the memory is usually write-combined.
  struct ParticleCounters {
    uint32_t vertexCount;
    uint32_t instanceCount; // live particles after the step, listed in the alive half of the index buffer
    uint32_t firstVertex;
    uint32_t firstInstance;
    uint32_t deadCount; // dead slots the update pass listed in the dead half of the index buffer
    uint32_t spawnTaken; // spawns that asked for a dead slot; those past deadCount are dropped
    uint32_t reserved[2];
  };

  static_assert(sizeof(ParticleCounters) == 32);
  static_assert(offsetof(ParticleCounters, instanceCount) == 4);
  static_assert(offsetof(ParticleCounters, deadCount) == 16);

  inline constexpr ParticleCounters PARTICLE_COUNTERS_RESET { PARTICLE_QUAD_VERTICES, 0, 0, 0, 0, 0, { 0, 0 } };

  // One simulation step of a system.
  struct ParticleStep {
    float seconds = 0.0f;
    float spawnWindow = 0.0f; // the span over which this step's spawns are spread
    uint32_t spawnCount = 0;
    uint32_t generation = 0;
    bool clear = false;
    std::optional<glm::mat4> convert; // moves the live particles into this step's simulation space first
    // From this step's simulation space to the unit box of each volume particles do not enter; those past
    // MAX_PARTICLE_EXCLUSION_VOLUMES are left out
    std::span<const glm::mat4> exclusions;
  };

  // Counts above MAX_PARTICLE_CURVE_KEYS are clamped (validation already refuses them). The color keys are packed as the
  // scene of the lighting space holds them.
  [[nodiscard]] ParticleParams packParticleParams(const ParticleEmitterDescription& description,
                                                  const ParticleStep& step,
                                                  const glm::mat4& model,
                                                  uint32_t seed,
                                                  LightingSpace space);

  // The leading bytes of params the shaders read: up to the last exclusion matrix it holds
  [[nodiscard]] size_t particleParamsBytes(const ParticleParams& params);

  // CPU mirrors of the shader's curve evaluation: piecewise linear between keys by time, clamped to the first and last
  // key outside them; no keys gives 1 (curve) or opaque white (gradient). Of keys with equal times the later one
  // counts for t at or after that time.
  [[nodiscard]] float evaluateParticleCurve(std::span<const ParticleCurveKey> keys,
                                            float t);
  [[nodiscard]] glm::vec4 evaluateParticleGradient(std::span<const ParticleColorKey> keys,
                                                   float t);

  // The flipbook frame of a particle, in [0, frameCount). With a frame rate it plays at that rate and loops; without one
  // (frameRate 0) it plays once over the lifetime, so frame k starts at age k / frameCount of it.
  [[nodiscard]] uint32_t particleFlipbookFrame(uint32_t frameCount,
                                               float frameRate,
                                               float age,
                                               float lifetime);

  // The texture coordinate of a quad corner (each axis in [-1, 1], y up on screen) in a flipbook frame. Frames run
  // row by row from the image's top left.
  [[nodiscard]] glm::vec2 particleSpriteUv(glm::vec2 corner,
                                           uint32_t frame,
                                           uint32_t columns,
                                           uint32_t rows);

  // The texture coordinates of a flipbook frame's cell as (min.x, min.y, max.x, max.y), laid out like particleSpriteUv:
  // the corners of particleSpriteUv lie on its edges. Mirrors flipbookCell in ParticleParams.glsl.
  [[nodiscard]] glm::vec4 particleFlipbookCell(uint32_t frame,
                                               uint32_t columns,
                                               uint32_t rows);

  // The coarsest mip level a flipbook is sampled at, so a cell still spans at least two texels there: with m the
  // smaller cell side in whole texels, floor(log2(m)) - 1, and 0 when m < 2. Mirrors flipbookMaxLod in
  // ParticleParams.glsl.
  [[nodiscard]] float particleFlipbookMaxLod(glm::vec2 textureSize,
                                             uint32_t columns,
                                             uint32_t rows);

  // The texel size of a mip level as MipChain builds it: each axis halved, rounded down, at least 1.
  // The shader reads it with textureSize.
  [[nodiscard]] glm::vec2 particleMipLevelSize(glm::vec2 baseSize,
                                               uint32_t level);

  // uv kept inside cell by half a texel of levelSize, the coarser mip level that trilinear filtering reads, so a
  // bilinear tap stays in the cell (exactly so when the cell's edges fall on that level's texel edges; otherwise those
  // texels already mix both frames). On an axis where that margin is at least half the cell, the cell's center.
  // Mirrors flipbookUv in ParticleParams.glsl.
  [[nodiscard]] glm::vec2 particleFlipbookUv(glm::vec2 uv,
                                             glm::vec4 cell,
                                             glm::vec2 levelSize);

  // The view-space position of a quad corner (each axis in [-1, 1], y up). Center and velocity are in world space; the
  // velocity is the particle's motion, speed curve included. Camera facing turns the quad by rotation in the view
  // plane. Horizontal lies flat in the world XZ plane, rotation turning it about world Y. Velocity stretches it along
  // the motion's direction on the view plane (corner.y = 1 leads), ignoring rotation, and is camera facing when the
  // motion is along the view direction or zero. Any other mode is camera facing. Mirrors cornerViewPosition in
  // ParticleParams.glsl.
  [[nodiscard]] glm::vec3 particleCornerViewPosition(const glm::mat4& view,
                                                     glm::vec3 center,
                                                     glm::vec3 velocity,
                                                     float size,
                                                     float rotation,
                                                     uint32_t facing,
                                                     float velocityStretch,
                                                     glm::vec2 corner);

  // The sort key of a view-space depth (negative in front of the camera): ascending keys run far to near. The float's
  // bits made monotonic (-0 counts as 0). NaN gets the largest live key, so a live particle always sorts before the
  // dead ones. Mirrors particleSortKey in ParticleParams.glsl.
  [[nodiscard]] uint32_t particleSortKey(float viewDepth);

  // The entries a sort of capacity particles runs over: capacity rounded up to a power of two
  [[nodiscard]] uint32_t particleSortCount(uint32_t capacity);

  // ceil(count / PARTICLE_GROUP_SIZE): the update pass's groups for the capacity, the spawn pass's for the step's spawns
  [[nodiscard]] uint32_t particleGroupCount(uint32_t count);

  // The index buffer's length in uints: the dead list in [0, capacity) and the alive list in [capacity, 2 * capacity)
  [[nodiscard]] uint64_t particleIndexCount(uint32_t capacity);

  // A step's spawns, spread evenly over the window before its end: the k-th youngest of count is window * (k + u) / count
  // old, u random in [0, 1).
  struct ParticleSpawnSpan {
    uint32_t count = 0;
    float window = 0.0f;
  };

  // The youngest part of a span at the same spawns per second: none older than maxLifetime (they would spawn dead) and
  // at most capacity. Unchanged when the window is not positive.
  [[nodiscard]] ParticleSpawnSpan trimParticleSpawns(const ParticleSpawnSpan& span,
                                                     float maxLifetime,
                                                     uint32_t capacity);

  // What a looping emitter that has always run emitted within lifetime.max before cycleTime, seconds into its cycle: the
  // rate over that time, rounded down, and each burst it reaches back to. One due at cycleTime has not fired, as in
  // ParticleEmitterClock. Saturates at the largest uint32_t. The window is lifetime.max, or 0 without spawns, so bursts
  // spread over it like the rate; trimParticleSpawns applies the capacity.
  [[nodiscard]] ParticleSpawnSpan prewarmSpawns(const ParticleEmitterDescription& description,
                                                float cycleTime);

  // Which of the frames-in-flight buffers holds the latest particles, and whether a slot's alive-count readback is
  // current. A system is simulated only on frames it is submitted, so the newest buffer is not always the previous
  // slot's.
  class ParticleFrameHistory {
  public:
    explicit ParticleFrameHistory(uint32_t framesInFlight);

    // Before simulating into slot: the slot holding the latest particles of the current epoch (it may equal slot), or
    // nullopt when there is none, in which case the step must clear. Then records slot as the latest, and the step as
    // the latest to spawn particles when spawns is set (only spawning raises the alive count).
    [[nodiscard]] std::optional<uint32_t> beginSimulation(uint32_t slot, bool spawns);

    // A restart or reallocation: earlier buffers and readbacks no longer count.
    void invalidate();

    // True once for a slot simulated in the current epoch whose readback has not been taken and is newer than every
    // readback taken so far, so counts never go back in time; call when the slot comes around again (its frame has
    // finished).
    [[nodiscard]] bool takeReadback(uint32_t slot);

    // Whether the alive count taken last is final: a readback of the current epoch was taken and no step begun after
    // its step spawns particles.
    [[nodiscard]] bool isCountSettled() const;

  private:
    std::optional<uint32_t> m_latest;
    uint64_t m_steps = 0;
    uint64_t m_lastTaken = 0;
    uint64_t m_epochStart = 0;
    uint64_t m_lastSpawnStep = 0;
    std::vector<uint64_t> m_slotSteps; // per slot: the step it holds a readback of, 0 for none
  };

  // The device limits a system's capacity must fit
  struct ParticleDeviceLimits {
    uint64_t maxStorageBufferRange = 0;
    uint32_t maxComputeWorkGroupCountX = 0;
    uint64_t maxMemoryAllocationSize = 0;
    uint32_t framesInFlight = 0;
  };

  // Alignment allowance per buffer in a system's shared allocation
  inline constexpr uint64_t PARTICLE_BUFFER_ALIGNMENT_SLACK = 64 * 1024;

  // The sort buffer of one frame slot: an entry for each of particleSortCount(capacity)
  [[nodiscard]] uint64_t particleSortBufferBytes(uint32_t capacity);

  // The bytes of a system's device-local allocation: its particle, index and sort buffers for every frame slot, with
  // PARTICLE_BUFFER_ALIGNMENT_SLACK for each buffer
  [[nodiscard]] uint64_t particleDeviceAllocationBytes(uint32_t capacity,
                                                       uint32_t framesInFlight);

  // Why a device cannot hold capacity particles (one problem, naming the limit), or empty when it can.
  [[nodiscard]] std::string findParticleCapacityProblem(uint32_t capacity,
                                                        const ParticleDeviceLimits& limits);
}

#endif
