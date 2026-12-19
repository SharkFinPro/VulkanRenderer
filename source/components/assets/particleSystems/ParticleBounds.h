#ifndef VKE_PARTICLEBOUNDS_H
#define VKE_PARTICLEBOUNDS_H

#include "ParticleEmitterDescription.h"
#include "utilities/Bounds.h"

#include <glm/mat4x4.hpp>

#include <array>
#include <cstddef>
#include <optional>

// Engine-independent: a conservative world-space box around every live particle of a system, so a view whose frustum
// misses it can skip the draw. The particles live only on the GPU, so the box comes from the description, the spawn
// shape and where the emitter spawned. See docs/architecture/resources.md.
namespace vke {
  // The largest speedOverLife and sizeOverLife values (the curves are piecewise linear and clamped to their end keys,
  // so the largest is at a key); 1 without keys
  [[nodiscard]] float particleSpeedCurveMax(const ParticleEmitterDescription& description);
  [[nodiscard]] float particleSizeCurveMax(const ParticleEmitterDescription& description);

  // The most any force accelerates a particle: the constant force, gravity and the noise (each axis within
  // noiseStrength)
  [[nodiscard]] float particleMaxAcceleration(const ParticleEmitterDescription& description);

  // An upper bound on how far a particle moves from its spawn point. speedScale scales the spawn speed: the model's
  // scale for a world-space spawn, whose velocity goes through the model.
  [[nodiscard]] float particleMaxTravel(const ParticleEmitterDescription& description,
                                        float speedScale = 1.0f);

  // The farthest a drawn quad corner reaches from its particle's center in the world, at the largest size and speed.
  // A velocity-facing quad stretches with the world velocity: spawnSpeedScale scales the spawn speed and forceScale
  // what the forces add. A world-space system scales only the spawn speed by the model; a local-space one draws its
  // whole velocity through the model, so both take the model's scale.
  [[nodiscard]] float particleMaxHalfExtent(const ParticleEmitterDescription& description,
                                            float spawnSpeedScale = 1.0f,
                                            float forceScale = 1.0f);

  // The box of the shape's spawn positions in the emitter's local space
  [[nodiscard]] AABB particleSpawnBounds(const ParticleShapeDescription& shape);

  // An upper bound on how much the model's linear part stretches a vector
  [[nodiscard]] float particleModelScale(const glm::mat4& model);

  // The world-space spawn boxes of a world-space system over time. A world-space particle keeps the place it spawned
  // at, so a moving emitter leaves a trail of boxes; each stays until no particle spawned in it can be alive. Fixed
  // capacity: past it the two oldest boxes merge, so the union only grows.
  class ParticleSpawnHistory {
  public:
    static constexpr size_t CAPACITY = 32;

    // A spawn box at a time (non-decreasing). The same box as the newest only raises its time. speedScale is the
    // model's scale at the spawn.
    void record(double time,
                const AABB& spawnBounds,
                float speedScale = 1.0f);

    // Drops the boxes older than maxAge before time, never the newest
    void expire(double time,
                double maxAge);

    // The union of the boxes; empty without any
    [[nodiscard]] AABB bounds() const;

    // The largest speedScale of the boxes; 1 without any
    [[nodiscard]] float speedScale() const;

    [[nodiscard]] size_t size() const;

    void clear();

  private:
    struct Entry {
      double time = 0.0;
      AABB box;
      float speedScale = 1.0f;
    };

    std::array<Entry, CAPACITY> m_entries;
    size_t m_count = 0;

    void dropOldest(size_t count);
    void mergeOldest();
  };

  // A world-space system: the spawn boxes grown by the travel and the half extent. Empty without any box.
  [[nodiscard]] AABB particleWorldBounds(const ParticleEmitterDescription& description,
                                         const ParticleSpawnHistory& history);

  // A local-space system, drawn through the model: the shape's spawn box grown by the travel in local space and moved
  // by the model, then grown by the half extent (a quad is sized in view space, not scaled by the model).
  [[nodiscard]] AABB particleWorldBounds(const ParticleEmitterDescription& description,
                                         const glm::mat4& model);

  // Whether a particle can reach farther under `to` than `from` bounds it: a larger lifetime.max, speed.max, size.max,
  // curve maximum or acceleration, a spawn box `from`'s does not hold, another space, velocity facing from another
  // facing, or a larger velocityStretch while facing velocity. The live particles keep simulating under the new
  // description, so only a change that grows none of these leaves them inside the old bound.
  [[nodiscard]] bool particleBoundsCanGrow(const ParticleEmitterDescription& from,
                                           const ParticleEmitterDescription& to);

  // A system's world bounds over its simulated steps. The bounding description is the current one, or an older, wider
  // one while its particles can live. A change that can grow the bound past it withholds the box until the larger of
  // its and the new lifetime.max of simulated time has passed; any other change keeps the bounding description for
  // its lifetime.max after the change.
  class ParticleBoundsTracker {
  public:
    void changeDescription(const ParticleEmitterDescription& from,
                           const ParticleEmitterDescription& to);

    // A simulated step of seconds under the description; clear and converted say what it did to the live particles
    void step(const ParticleEmitterDescription& description,
              const glm::mat4& model,
              float seconds,
              bool clear,
              bool converted);

    // Empty while withheld or when the box is not finite
    [[nodiscard]] std::optional<AABB> bounds() const;

  private:
    // Simulated seconds so far, independent of the clock's looping, and the time from which the box is trusted again
    double m_time = 0.0;
    double m_boundedAfter = 0.0;
    ParticleSpawnHistory m_history;
    std::optional<AABB> m_bounds;

    // An older description that still bounds live particles, until m_widerUntil (without its texture)
    std::optional<ParticleEmitterDescription> m_wider;
    double m_widerUntil = 0.0;

    void hold(float seconds);
    void expireWider();
  };
}

#endif
