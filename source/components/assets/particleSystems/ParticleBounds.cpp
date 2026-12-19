#include "ParticleBounds.h"
#include "ParticleParams.h"

#include <glm/common.hpp>
#include <glm/geometric.hpp>
#include <glm/vec3.hpp>
#include <glm/vector_relational.hpp>

#include <algorithm>
#include <cmath>
#include <span>

namespace vke {
  namespace {
    float curveMax(const std::span<const ParticleCurveKey> keys)
    {
      if (keys.empty())
      {
        return 1.0f;
      }

      float largest = keys.front().value;

      for (const ParticleCurveKey& key : keys)
      {
        largest = std::max(largest, key.value);
      }

      return largest;
    }

    AABB grow(const AABB& box,
              const float amount)
    {
      if (box.isEmpty())
      {
        return box;
      }

      return { box.min - glm::vec3(amount), box.max + glm::vec3(amount) };
    }

    AABB unite(const AABB& a,
               const AABB& b)
    {
      return { glm::min(a.min, b.min), glm::max(a.max, b.max) };
    }

    // The shader sums float steps, so a particle may overshoot an exact bound by rounding: grow the box by a little
    // more than that, relative to its farthest coordinate
    AABB withRoundingMargin(const AABB& box)
    {
      if (box.isEmpty())
      {
        return box;
      }

      const glm::vec3 farthest = glm::max(glm::abs(box.min), glm::abs(box.max));

      return grow(box, 1e-4f * std::max({ farthest.x, farthest.y, farthest.z, 1.0f }));
    }

    bool sameBox(const AABB& a,
                 const AABB& b)
    {
      return a.min == b.min && a.max == b.max;
    }

    bool isFinite(const glm::vec3& v)
    {
      return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
    }

    bool holds(const AABB& outer,
               const AABB& inner)
    {
      return glm::all(glm::lessThanEqual(outer.min, inner.min)) && glm::all(glm::lessThanEqual(inner.max, outer.max));
    }

    // The scalars the travel and the half extent grow with
    bool reachCanGrow(const ParticleEmitterDescription& from,
                      const ParticleEmitterDescription& to)
    {
      return to.lifetime.max > from.lifetime.max || to.speed.max > from.speed.max || to.size.max > from.size.max ||
             particleSpeedCurveMax(to) > particleSpeedCurveMax(from) ||
             particleSizeCurveMax(to) > particleSizeCurveMax(from) ||
             particleMaxAcceleration(to) > particleMaxAcceleration(from);
    }

    // Only velocity facing stretches a quad past the flat half extent
    bool facingCanGrow(const ParticleEmitterDescription& from,
                       const ParticleEmitterDescription& to)
    {
      if (to.facing != ParticleFacing::velocity)
      {
        return false;
      }

      return from.facing != ParticleFacing::velocity || to.velocityStretch > from.velocityStretch;
    }
  }

  float particleSpeedCurveMax(const ParticleEmitterDescription& description)
  {
    return curveMax(description.speedOverLife);
  }

  float particleSizeCurveMax(const ParticleEmitterDescription& description)
  {
    return curveMax(description.sizeOverLife);
  }

  float particleMaxAcceleration(const ParticleEmitterDescription& description)
  {
    // Noise is in [-1, 1] on each axis, so its length is at most sqrt(3)
    return glm::length(description.constantForce) + PARTICLE_GRAVITY * std::abs(description.gravityMultiplier) +
           description.noiseStrength * std::sqrt(3.0f);
  }

  // Drag only shrinks the velocity, so after t seconds it is at most speed + a * t. Each step moves the particle by
  // its velocity times the speed curve times the step, and the steps of a live particle add up to less than the
  // lifetime L with none longer than L, so the sum of steps * (speed + a * t) is at most speed * L + a * L * L.
  float particleMaxTravel(const ParticleEmitterDescription& description,
                          const float speedScale)
  {
    const float lifetime = description.lifetime.max;

    return particleSpeedCurveMax(description) * (description.speed.max * speedScale * lifetime +
                                                 particleMaxAcceleration(description) * lifetime * lifetime);
  }

  float particleMaxHalfExtent(const ParticleEmitterDescription& description,
                              const float spawnSpeedScale,
                              const float forceScale)
  {
    const float size = description.size.max * particleSizeCurveMax(description);
    const float flat = 0.5f * std::sqrt(2.0f) * size;

    if (description.facing != ParticleFacing::velocity)
    {
      return flat;
    }

    const float speed = particleSpeedCurveMax(description) *
                        (description.speed.max * spawnSpeedScale +
                         particleMaxAcceleration(description) * description.lifetime.max * forceScale);
    const float length = size + speed * description.velocityStretch;

    return 0.5f * std::sqrt(size * size + length * length);
  }

  AABB particleSpawnBounds(const ParticleShapeDescription& shape)
  {
    switch (shape.type)
    {
      case ParticleEmitterShape::sphere:
        return { glm::vec3(-shape.radius), glm::vec3(shape.radius) };
      case ParticleEmitterShape::cone:
        return { { -shape.radius, 0.0f, -shape.radius }, { shape.radius, 0.0f, shape.radius } };
      case ParticleEmitterShape::box:
        return { -0.5f * shape.boxSize, 0.5f * shape.boxSize };
      case ParticleEmitterShape::point:
        break;
    }

    return { glm::vec3(0.0f), glm::vec3(0.0f) };
  }

  float particleModelScale(const glm::mat4& model)
  {
    // The spectral norm is at most the square root of the largest column sum times the largest row sum
    glm::vec3 columns { 0.0f };
    glm::vec3 rows { 0.0f };

    for (int column = 0; column < 3; ++column)
    {
      for (int row = 0; row < 3; ++row)
      {
        const float value = std::abs(model[column][row]);

        columns[column] += value;
        rows[row] += value;
      }
    }

    return std::sqrt(std::max({ columns.x, columns.y, columns.z }) * std::max({ rows.x, rows.y, rows.z }));
  }

  void ParticleSpawnHistory::record(const double time,
                                    const AABB& spawnBounds,
                                    const float speedScale)
  {
    if (m_count > 0)
    {
      Entry& newest = m_entries[m_count - 1];

      if (sameBox(newest.box, spawnBounds) && newest.speedScale == speedScale)
      {
        newest.time = std::max(newest.time, time);

        return;
      }
    }

    if (m_count == CAPACITY)
    {
      mergeOldest();
    }

    m_entries[m_count++] = { .time = time, .box = spawnBounds, .speedScale = speedScale };
  }

  void ParticleSpawnHistory::expire(const double time,
                                    const double maxAge)
  {
    size_t expired = 0;

    while (expired + 1 < m_count && m_entries[expired].time < time - maxAge)
    {
      ++expired;
    }

    dropOldest(expired);
  }

  AABB ParticleSpawnHistory::bounds() const
  {
    AABB all;

    for (size_t i = 0; i < m_count; ++i)
    {
      all = unite(all, m_entries[i].box);
    }

    return all;
  }

  float ParticleSpawnHistory::speedScale() const
  {
    float largest = 1.0f;

    for (size_t i = 0; i < m_count; ++i)
    {
      largest = std::max(largest, m_entries[i].speedScale);
    }

    return largest;
  }

  size_t ParticleSpawnHistory::size() const
  {
    return m_count;
  }

  void ParticleSpawnHistory::clear()
  {
    m_count = 0;
  }

  void ParticleSpawnHistory::dropOldest(const size_t count)
  {
    if (count == 0)
    {
      return;
    }

    std::move(m_entries.begin() + static_cast<std::ptrdiff_t>(count),
              m_entries.begin() + static_cast<std::ptrdiff_t>(m_count), m_entries.begin());

    m_count -= count;
  }

  void ParticleSpawnHistory::mergeOldest()
  {
    m_entries[1].box = unite(m_entries[0].box, m_entries[1].box);
    m_entries[1].speedScale = std::max(m_entries[0].speedScale, m_entries[1].speedScale);

    dropOldest(1);
  }

  AABB particleWorldBounds(const ParticleEmitterDescription& description,
                           const ParticleSpawnHistory& history)
  {
    const float scale = history.speedScale();

    return withRoundingMargin(grow(history.bounds(),
                                   particleMaxTravel(description, scale) + particleMaxHalfExtent(description, scale)));
  }

  AABB particleWorldBounds(const ParticleEmitterDescription& description,
                           const glm::mat4& model)
  {
    const AABB local = grow(particleSpawnBounds(description.shape), particleMaxTravel(description));

    const float scale = particleModelScale(model);

    return withRoundingMargin(grow(transformAABB(local, model), particleMaxHalfExtent(description, scale, scale)));
  }

  bool particleBoundsCanGrow(const ParticleEmitterDescription& from,
                             const ParticleEmitterDescription& to)
  {
    return from.space != to.space || reachCanGrow(from, to) || facingCanGrow(from, to) ||
           !holds(particleSpawnBounds(from.shape), particleSpawnBounds(to.shape));
  }

  void ParticleBoundsTracker::changeDescription(const ParticleEmitterDescription& from,
                                                const ParticleEmitterDescription& to)
  {
    expireWider();

    const ParticleEmitterDescription& bounding = m_wider ? *m_wider : from;

    if (particleBoundsCanGrow(bounding, to))
    {
      // Every live particle spawned under a description the bounding one holds, so it is gone after its lifetime
      hold(std::max(bounding.lifetime.max, to.lifetime.max));
      m_wider.reset();

      return;
    }

    m_widerUntil = std::max(m_widerUntil, m_time + bounding.lifetime.max);

    if (!m_wider)
    {
      // Only the bound is read; a texture held here would outlive its release
      m_wider = from;
      m_wider->texture.reset();
    }
  }

  void ParticleBoundsTracker::step(const ParticleEmitterDescription& description,
                                   const glm::mat4& model,
                                   const float seconds,
                                   const bool clear,
                                   const bool converted)
  {
    m_time += seconds;

    expireWider();

    const ParticleEmitterDescription& bounding = m_wider ? *m_wider : description;

    if (clear)
    {
      m_history.clear();
    }

    if (converted)
    {
      hold(bounding.lifetime.max);
    }

    AABB box;

    if (description.space == ParticleSimulationSpace::world)
    {
      m_history.record(m_time, transformAABB(particleSpawnBounds(description.shape), model), particleModelScale(model));
      m_history.expire(m_time, bounding.lifetime.max);

      box = particleWorldBounds(bounding, m_history);
    }
    else
    {
      box = particleWorldBounds(bounding, model);
    }

    const bool finite = isFinite(box.min) && isFinite(box.max);

    m_bounds = m_time >= m_boundedAfter && finite ? std::optional<AABB>(box) : std::nullopt;
  }

  std::optional<AABB> ParticleBoundsTracker::bounds() const
  {
    return m_bounds;
  }

  void ParticleBoundsTracker::hold(const float seconds)
  {
    m_boundedAfter = std::max(m_boundedAfter, m_time + seconds);
    m_bounds.reset();
  }

  void ParticleBoundsTracker::expireWider()
  {
    if (m_wider && m_time >= m_widerUntil)
    {
      m_wider.reset();
    }
  }
}
