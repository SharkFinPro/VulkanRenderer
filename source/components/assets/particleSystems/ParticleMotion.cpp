#include "ParticleMotion.h"
#include "ParticleParams.h"

#include <glm/common.hpp>
#include <glm/matrix.hpp>

#include <algorithm>
#include <cmath>
#include <limits>

namespace vke {
  namespace {
    float lerp(const float a,
               const float b,
               const float t)
    {
      return a + (b - a) * t;
    }

    // In [-1, 1]
    float latticeValue(const glm::ivec3& cell,
                       const uint32_t key)
    {
      const uint32_t hash = particleHash(static_cast<uint32_t>(cell.x) ^
                                         particleHash(static_cast<uint32_t>(cell.y) ^
                                                      particleHash(static_cast<uint32_t>(cell.z) ^ key)));

      return static_cast<float>(hash >> 8) * (2.0f / 16777216.0f) - 1.0f;
    }

    float valueNoise(const glm::vec3& unclamped,
                     const uint32_t seed,
                     const uint32_t channel)
    {
      const uint32_t key = particleHash(seed ^ particleHash(channel + 0x9E3779B9u));
      const glm::vec3 point = glm::clamp(unclamped, -PARTICLE_NOISE_LIMIT, PARTICLE_NOISE_LIMIT);
      const glm::vec3 floored { std::floor(point.x), std::floor(point.y), std::floor(point.z) };
      const glm::ivec3 cell { floored };
      const glm::vec3 f = point - floored;
      const glm::vec3 w = f * f * (3.0f - 2.0f * f);

      const auto at = [&cell, key](const int x, const int y, const int z) {
        return latticeValue(cell + glm::ivec3 { x, y, z }, key);
      };

      const float x00 = lerp(at(0, 0, 0), at(1, 0, 0), w.x);
      const float x10 = lerp(at(0, 1, 0), at(1, 1, 0), w.x);
      const float x01 = lerp(at(0, 0, 1), at(1, 0, 1), w.x);
      const float x11 = lerp(at(0, 1, 1), at(1, 1, 1), w.x);

      return lerp(lerp(x00, x10, w.y), lerp(x01, x11, w.y), w.z);
    }
  }

  ParticleForces particleForces(const ParticleEmitterDescription& description,
                                const uint32_t seed)
  {
    return {
      .acceleration = description.constantForce + glm::vec3 { 0.0f, -PARTICLE_GRAVITY * description.gravityMultiplier,
                                                              0.0f },
      .drag = description.drag,
      .noiseStrength = description.noiseStrength,
      .noiseFrequency = description.noiseFrequency,
      .noiseSeed = seed,
      .speedOverLife = description.speedOverLife
    };
  }

  uint32_t particleHash(const uint32_t value)
  {
    const uint32_t state = value * 747796405u + 2891336453u;
    const uint32_t word = ((state >> ((state >> 28u) + 4u)) ^ state) * 277803737u;

    return (word >> 22u) ^ word;
  }

  glm::vec3 particleNoise(const glm::vec3 point,
                          const uint32_t seed)
  {
    return {
      valueNoise(point, seed, 0),
      valueNoise(point, seed, 1),
      valueNoise(point, seed, 2)
    };
  }

  glm::vec3 particleForceAt(const ParticleForces& forces,
                            const glm::vec3 position)
  {
    if (forces.noiseStrength == 0.0f)
    {
      return forces.acceleration;
    }

    return forces.acceleration + forces.noiseStrength * particleNoise(position * forces.noiseFrequency,
                                                                      forces.noiseSeed);
  }

  ParticleMotion stepParticleMotion(const ParticleForces& forces,
                                    ParticleMotion motion,
                                    const float dt,
                                    const float age)
  {
    const float t = std::clamp(age / motion.lifetime, 0.0f, 1.0f);

    motion.velocity += particleForceAt(forces, motion.position) * dt;
    motion.velocity /= 1.0f + forces.drag * dt;
    motion.position += motion.velocity * evaluateParticleCurve(forces.speedOverLife, t) * dt;
    motion.age = age;

    return motion;
  }

  ParticleMotion advanceParticleMotion(const ParticleForces& forces,
                                       const ParticleMotion& motion,
                                       const float dt)
  {
    return stepParticleMotion(forces, motion, dt, motion.age + dt);
  }

  uint32_t particleCatchUpSteps(const float age)
  {
    if (!(age > 0.0f))
    {
      return 0;
    }

    const float steps = std::ceil(age * PARTICLE_CATCH_UP_RATE);

    return steps >= static_cast<float>(PARTICLE_CATCH_UP_MAX_STEPS) ? PARTICLE_CATCH_UP_MAX_STEPS
                                                                    : std::max(1u, static_cast<uint32_t>(steps));
  }

  ParticleMotion catchUpParticleMotion(const ParticleForces& forces,
                                       ParticleMotion motion,
                                       const float age)
  {
    const uint32_t steps = particleCatchUpSteps(age);
    const float dt = steps > 0 ? age / static_cast<float>(steps) : 0.0f;

    for (uint32_t i = 1; i <= steps; ++i)
    {
      motion = stepParticleMotion(forces, motion, dt, age * static_cast<float>(i) / static_cast<float>(steps));
    }

    motion.age = age;

    return motion;
  }

  std::optional<glm::mat4> particleSpaceConversion(const ParticleSimulationSpace from,
                                                   const ParticleSimulationSpace to,
                                                   const glm::mat4& model)
  {
    if (from == to)
    {
      return glm::mat4(1.0f);
    }

    if (to == ParticleSimulationSpace::world)
    {
      return model;
    }

    const float determinant = glm::determinant(model);

    if (!std::isfinite(determinant) || std::abs(determinant) < std::numeric_limits<float>::min())
    {
      return std::nullopt;
    }

    return glm::inverse(model);
  }
}
