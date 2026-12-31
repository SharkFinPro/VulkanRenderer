#include "ParticleParams.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <glm/common.hpp>
#include <glm/geometric.hpp>
#include <glm/mat3x3.hpp>
#include <limits>
#include <string>

namespace vke {
  namespace {
    constexpr uint32_t MAX_KEYS = MAX_PARTICLE_CURVE_KEYS;

    uint32_t clampKeyCount(const size_t count)
    {
      return static_cast<uint32_t>(std::min<size_t>(count, MAX_KEYS));
    }

    void packCurve(const std::vector<ParticleCurveKey>& keys,
                   glm::vec4 (&values)[2],
                   glm::vec4 (&times)[2])
    {
      const uint32_t count = clampKeyCount(keys.size());

      for (uint32_t i = 0; i < count; ++i)
      {
        values[i / 4][static_cast<int>(i % 4)] = keys[i].value;
        times[i / 4][static_cast<int>(i % 4)] = keys[i].time;
      }
    }

    void packColors(const std::vector<ParticleColorKey>& keys,
                    const LightingSpace space,
                    ParticleParams& params)
    {
      const uint32_t count = clampKeyCount(keys.size());

      for (uint32_t i = 0; i < count; ++i)
      {
        params.colorKeys[i] = sceneColor(keys[i].color, space);
        params.colorTimes[i / 4][static_cast<int>(i % 4)] = keys[i].time;
      }
    }

    uint32_t packFlags(const ParticleEmitterDescription& description,
                       const ParticleStep& step)
    {
      uint32_t flags = 0;

      flags |= step.clear ? PARTICLE_FLAG_CLEAR : 0u;
      flags |= step.convert && !step.clear ? PARTICLE_FLAG_CONVERT_SPACE : 0u;
      flags |= description.shape.surfaceOnly ? PARTICLE_FLAG_SURFACE_ONLY : 0u;
      flags |= description.shape.randomDirection ? PARTICLE_FLAG_RANDOM_DIRECTION : 0u;
      flags |= description.space == ParticleSimulationSpace::local ? PARTICLE_FLAG_LOCAL_SPACE : 0u;
      flags |= description.texture ? PARTICLE_FLAG_TEXTURED : 0u;
      flags |= description.blend == ParticleBlend::alpha ? PARTICLE_FLAG_SORTED : 0u;

      return flags;
    }

    void packRanges(const ParticleEmitterDescription& d,
                    ParticleParams& params)
    {
      params.lifetimeSpeed = { d.lifetime.min, d.lifetime.max, d.speed.min, d.speed.max };
      params.sizeRotation = { d.size.min, d.size.max, d.rotation.min, d.rotation.max };
      params.spinDragCone = { d.angularVelocity.min, d.angularVelocity.max, d.drag, d.shape.coneAngle };
      params.forceGravity = { d.constantForce, -PARTICLE_GRAVITY * d.gravityMultiplier };
      params.boxRadius = { d.shape.boxSize, d.shape.radius };
    }

    // Index of the last key at or before t, or -1 when t is before the first
    template <typename Key>
    int lastKeyAtOrBefore(std::span<const Key> keys,
                          const float t)
    {
      int last = -1;

      for (size_t i = 0; i < keys.size() && i < MAX_KEYS; ++i)
      {
        if (keys[i].time <= t)
        {
          last = static_cast<int>(i);
        }
      }

      return last;
    }

    float blendFactor(const float t0,
                      const float t1,
                      const float t)
    {
      return t1 > t0 ? (t - t0) / (t1 - t0) : 0.0f;
    }
  }

  ParticleParams packParticleParams(const ParticleEmitterDescription& description,
                                    const ParticleStep& step,
                                    const glm::mat4& model,
                                    const uint32_t seed,
                                    const LightingSpace space)
  {
    ParticleParams params {};

    params.model = model;

    packColors(description.colorOverLife, space, params);
    packCurve(description.sizeOverLife, params.sizeValues, params.sizeTimes);
    packCurve(description.speedOverLife, params.speedValues, params.speedTimes);
    packRanges(description, params);

    params.timing = { step.seconds, step.spawnWindow, 0.0f, 0.0f };
    const auto exclusions = static_cast<uint32_t>(std::min<size_t>(step.exclusions.size(),
                                                                   MAX_PARTICLE_EXCLUSION_VOLUMES));
    std::copy_n(step.exclusions.begin(), exclusions, params.exclusions);
    params.spawn = { description.maxParticles, step.spawnCount, seed, exclusions };

    const uint32_t counts = clampKeyCount(description.colorOverLife.size()) |
                            (clampKeyCount(description.sizeOverLife.size()) << 8) |
                            (clampKeyCount(description.speedOverLife.size()) << 16);

    params.options = { static_cast<uint32_t>(description.shape.type), packFlags(description, step), step.generation,
                       counts };
    params.noise = { description.noiseStrength, description.noiseFrequency, 0.0f, 0.0f };
    params.convert = step.convert.value_or(glm::mat4(1.0f));
    params.sprite = { static_cast<float>(description.flipbook.columns), static_cast<float>(description.flipbook.rows),
                      description.flipbook.frameRate, 0.0f };
    params.facing = { static_cast<float>(description.facing), description.velocityStretch, 0.0f, 0.0f };

    return params;
  }

  size_t particleParamsBytes(const ParticleParams& params)
  {
    return offsetof(ParticleParams, exclusions) + params.spawn.w * sizeof(glm::mat4);
  }

  float evaluateParticleCurve(const std::span<const ParticleCurveKey> keys,
                              const float t)
  {
    if (keys.empty())
    {
      return 1.0f;
    }

    const int last = lastKeyAtOrBefore(keys, t);

    if (last < 0)
    {
      return keys.front().value;
    }

    const size_t count = std::min<size_t>(keys.size(), MAX_KEYS);

    if (static_cast<size_t>(last) + 1 >= count)
    {
      return keys[count - 1].value;
    }

    const ParticleCurveKey& a = keys[static_cast<size_t>(last)];
    const ParticleCurveKey& b = keys[static_cast<size_t>(last) + 1];

    return a.value + (b.value - a.value) * blendFactor(a.time, b.time, t);
  }

  glm::vec4 evaluateParticleGradient(const std::span<const ParticleColorKey> keys,
                                     const float t)
  {
    if (keys.empty())
    {
      return glm::vec4 { 1.0f };
    }

    const int last = lastKeyAtOrBefore(keys, t);

    if (last < 0)
    {
      return keys.front().color;
    }

    const size_t count = std::min<size_t>(keys.size(), MAX_KEYS);

    if (static_cast<size_t>(last) + 1 >= count)
    {
      return keys[count - 1].color;
    }

    const ParticleColorKey& a = keys[static_cast<size_t>(last)];
    const ParticleColorKey& b = keys[static_cast<size_t>(last) + 1];

    return a.color + (b.color - a.color) * blendFactor(a.time, b.time, t);
  }

  uint32_t particleFlipbookFrame(const uint32_t frameCount,
                                 const float frameRate,
                                 const float age,
                                 const float lifetime)
  {
    if (frameCount <= 1)
    {
      return 0;
    }

    const auto count = static_cast<float>(frameCount);

    if (frameRate > 0.0f)
    {
      return static_cast<uint32_t>(std::fmod(std::floor(std::max(age, 0.0f) * frameRate), count));
    }

    if (!(lifetime > 0.0f))
    {
      return 0;
    }

    const float frame = std::floor(std::clamp(age / lifetime, 0.0f, 1.0f) * count);

    return static_cast<uint32_t>(std::min(frame, count - 1.0f));
  }

  glm::vec2 particleSpriteUv(const glm::vec2 corner,
                             const uint32_t frame,
                             const uint32_t columns,
                             const uint32_t rows)
  {
    const auto cols = static_cast<float>(columns);
    const auto cellColumn = static_cast<float>(frame % columns);
    const auto cellRow = static_cast<float>(frame / columns);

    return { (0.5f + 0.5f * corner.x + cellColumn) / cols,
             (0.5f - 0.5f * corner.y + cellRow) / static_cast<float>(rows) };
  }

  glm::vec4 particleFlipbookCell(const uint32_t frame,
                                 const uint32_t columns,
                                 const uint32_t rows)
  {
    const auto cols = static_cast<float>(columns);
    const auto rowCount = static_cast<float>(rows);
    const auto column = static_cast<float>(frame % columns);
    const auto row = static_cast<float>(frame / columns);

    return { column / cols, row / rowCount, (column + 1.0f) / cols, (row + 1.0f) / rowCount };
  }

  float particleFlipbookMaxLod(const glm::vec2 textureSize,
                               const uint32_t columns,
                               const uint32_t rows)
  {
    const auto cellSide = static_cast<uint32_t>(std::min(textureSize.x / static_cast<float>(columns),
                                                         textureSize.y / static_cast<float>(rows)));

    if (cellSide < 2)
    {
      return 0.0f;
    }

    return static_cast<float>(std::bit_width(cellSide) - 2);
  }

  glm::vec2 particleMipLevelSize(const glm::vec2 baseSize,
                                 const uint32_t level)
  {
    const float scale = std::exp2(static_cast<float>(level));

    return glm::max(glm::floor(baseSize / scale), glm::vec2(1.0f));
  }

  namespace {
    float clampInsideCell(const float value,
                          const float low,
                          const float high,
                          const float inset)
    {
      if (inset >= 0.5f * (high - low))
      {
        return 0.5f * (low + high);
      }

      return std::clamp(value, low + inset, high - inset);
    }
  }

  glm::vec2 particleFlipbookUv(const glm::vec2 uv,
                               const glm::vec4 cell,
                               const glm::vec2 levelSize)
  {
    const glm::vec2 inset = 0.5f / levelSize;

    return { clampInsideCell(uv.x, cell.x, cell.z, inset.x), clampInsideCell(uv.y, cell.y, cell.w, inset.y) };
  }

  glm::vec3 particleCornerViewPosition(const glm::mat4& view,
                                       const glm::vec3 center,
                                       const glm::vec3 velocity,
                                       const float size,
                                       const float rotation,
                                       const uint32_t facing,
                                       const float velocityStretch,
                                       const glm::vec2 corner)
  {
    const glm::vec3 viewCenter = glm::vec3(view * glm::vec4(center, 1.0f));
    const float c = std::cos(rotation);
    const float s = std::sin(rotation);
    const glm::vec2 rotated { c * corner.x - s * corner.y, s * corner.x + c * corner.y };

    if (facing == PARTICLE_FACING_HORIZONTAL)
    {
      return glm::vec3(view * glm::vec4(center + glm::vec3(rotated.x, 0.0f, rotated.y) * size * 0.5f, 1.0f));
    }

    const glm::vec2 direction = glm::vec2(glm::mat3(view) * velocity);

    if (facing == PARTICLE_FACING_VELOCITY && glm::length(direction) >= 1e-6f)
    {
      const glm::vec2 axis = glm::normalize(direction);
      const glm::vec2 side { axis.y, -axis.x };
      const float halfLength = 0.5f * (size + glm::length(velocity) * velocityStretch);

      return viewCenter + glm::vec3(side * corner.x * (0.5f * size) + axis * corner.y * halfLength, 0.0f);
    }

    return viewCenter + glm::vec3(rotated * size * 0.5f, 0.0f);
  }

  uint32_t particleGroupCount(const uint32_t count)
  {
    return static_cast<uint32_t>((static_cast<uint64_t>(count) + PARTICLE_GROUP_SIZE - 1) / PARTICLE_GROUP_SIZE);
  }

  uint32_t particleSortKey(const float viewDepth)
  {
    if (std::isnan(viewDepth))
    {
      return PARTICLE_SORT_DEAD_KEY - 1u;
    }

    uint32_t bits = std::bit_cast<uint32_t>(viewDepth);

    bits = bits == 0x80000000u ? 0u : bits;

    return (bits & 0x80000000u) != 0u ? ~bits : bits | 0x80000000u;
  }

  uint32_t particleSortCount(const uint32_t capacity)
  {
    return std::bit_ceil(std::max(capacity, 1u));
  }

  uint64_t particleIndexCount(const uint32_t capacity)
  {
    return 2 * static_cast<uint64_t>(capacity);
  }

  ParticleSpawnSpan prewarmSpawns(const ParticleEmitterDescription& description,
                                  const float cycleTime)
  {
    const double window = description.lifetime.max;
    const double duration = description.duration;

    // The tolerance the clock floors with
    double total = std::floor(static_cast<double>(description.rate) * window + 1e-5);

    for (const ParticleBurst& burst : description.bursts)
    {
      // Its age in the cycle k before this one is k * duration + sinceBurst: those in (0, window) are counted
      const double sinceBurst = static_cast<double>(cycleTime) - burst.time;
      const double cycles = std::ceil((window - sinceBurst) / duration) - (sinceBurst > 0.0 ? 0.0 : 1.0);
      total += std::max(0.0, cycles) * burst.count;
    }

    const double largest = std::numeric_limits<uint32_t>::max();

    return {
      .count = static_cast<uint32_t>(std::min(total, largest)),
      .window = total > 0.0 ? description.lifetime.max : 0.0f
    };
  }

  ParticleSpawnSpan trimParticleSpawns(const ParticleSpawnSpan& span,
                                       const float maxLifetime,
                                       const uint32_t capacity)
  {
    if (span.count == 0 || !(span.window > 0.0f))
    {
      return { std::min(span.count, capacity), span.window };
    }

    // Spawns per second of the window, kept for the youngest that can be alive and fit
    const double perSecond = static_cast<double>(span.count) / span.window;
    const double alive = std::ceil(perSecond * std::min(span.window, std::max(maxLifetime, 0.0f)));
    const double count = std::min({ alive, static_cast<double>(span.count), static_cast<double>(capacity) });

    return { static_cast<uint32_t>(count), static_cast<float>(count / perSecond) };
  }

  ParticleFrameHistory::ParticleFrameHistory(const uint32_t framesInFlight)
    : m_slotSteps(framesInFlight, 0)
  {}

  std::optional<uint32_t> ParticleFrameHistory::beginSimulation(const uint32_t slot,
                                                                 const bool spawns)
  {
    const std::optional<uint32_t> latest = m_latest;

    m_latest = slot;
    m_slotSteps[slot] = ++m_steps;

    if (spawns)
    {
      m_lastSpawnStep = m_steps;
    }

    return latest;
  }

  void ParticleFrameHistory::invalidate()
  {
    m_latest.reset();
    std::fill(m_slotSteps.begin(), m_slotSteps.end(), 0);
    m_lastTaken = m_steps;
    m_epochStart = m_steps;
  }

  bool ParticleFrameHistory::takeReadback(const uint32_t slot)
  {
    const uint64_t step = m_slotSteps[slot];
    m_slotSteps[slot] = 0;

    if (step <= m_lastTaken)
    {
      return false;
    }

    m_lastTaken = step;

    return true;
  }

  bool ParticleFrameHistory::isCountSettled() const
  {
    return m_lastTaken > m_epochStart && m_lastSpawnStep <= m_lastTaken;
  }

  uint64_t particleSortBufferBytes(const uint32_t capacity)
  {
    return static_cast<uint64_t>(particleSortCount(capacity)) * PARTICLE_SORT_ENTRY_BYTES;
  }

  uint64_t particleDeviceAllocationBytes(const uint32_t capacity,
                                         const uint32_t framesInFlight)
  {
    const uint64_t perFrame = static_cast<uint64_t>(capacity) * PARTICLE_BYTES +
                              particleIndexCount(capacity) * sizeof(uint32_t) + particleSortBufferBytes(capacity) +
                              3 * PARTICLE_BUFFER_ALIGNMENT_SLACK;

    return perFrame * framesInFlight;
  }

  std::string findParticleCapacityProblem(const uint32_t capacity,
                                          const ParticleDeviceLimits& limits)
  {
    const uint64_t maxStorageBufferRange = limits.maxStorageBufferRange;
    const uint32_t maxComputeWorkGroupCountX = limits.maxComputeWorkGroupCountX;
    const uint64_t bytes = std::max<uint64_t>(static_cast<uint64_t>(capacity) * PARTICLE_BYTES,
                                              particleSortBufferBytes(capacity));
    const uint64_t allocation = particleDeviceAllocationBytes(capacity, limits.framesInFlight);

    if (allocation > limits.maxMemoryAllocationSize)
    {
      return "maxParticles " + std::to_string(capacity) + " needs a " + std::to_string(allocation) +
             " byte allocation, more than the device's maxMemoryAllocationSize of " +
             std::to_string(limits.maxMemoryAllocationSize);
    }

    if (bytes > maxStorageBufferRange)
    {
      return "maxParticles " + std::to_string(capacity) + " needs " + std::to_string(bytes) +
             " bytes of storage buffer, more than the device's maxStorageBufferRange of " +
             std::to_string(maxStorageBufferRange);
    }

    if (particleGroupCount(capacity) > maxComputeWorkGroupCountX)
    {
      return "maxParticles " + std::to_string(capacity) + " needs " + std::to_string(particleGroupCount(capacity)) +
             " workgroups, more than the device's maxComputeWorkGroupCount of " +
             std::to_string(maxComputeWorkGroupCountX);
    }

    return {};
  }
}
