#ifndef VKE_PARTICLEMOTION_H
#define VKE_PARTICLEMOTION_H

#include "ParticleEmitterDescription.h"

#include <glm/mat4x4.hpp>
#include <glm/vec3.hpp>

#include <cstdint>
#include <optional>
#include <span>

// Engine-independent C++ mirror of the particle step in shaders/particles/Particle.comp and ParticleParams.glsl, for
// headless checks and for tests that compare read-back particles with it. Change both together.
namespace vke {
  // Catch-up sub-steps: at most this long each, and at most PARTICLE_CATCH_UP_MAX_STEPS of them for one spawn
  inline constexpr float PARTICLE_CATCH_UP_RATE = 120.0f;
  inline constexpr uint32_t PARTICLE_CATCH_UP_MAX_STEPS = 32;
  // Noise is sampled within this many cells of the origin, so a lattice cell always fits an int
  inline constexpr float PARTICLE_NOISE_LIMIT = 1.0e9f;

  // The forces of a step, as the shader reads them from ParticleParams
  struct ParticleForces {
    glm::vec3 acceleration { 0.0f }; // gravity and the constant force
    float drag = 0.0f;
    float noiseStrength = 0.0f;
    float noiseFrequency = 1.0f;
    uint32_t noiseSeed = 0; // the system's seed
    std::span<const ParticleCurveKey> speedOverLife;
  };

  struct ParticleMotion {
    glm::vec3 position { 0.0f };
    float age = 0.0f;
    glm::vec3 velocity { 0.0f };
    float lifetime = 0.0f;
  };

  // The description's forces; it must outlive the result, which views its speed curve
  [[nodiscard]] ParticleForces particleForces(const ParticleEmitterDescription& description,
                                              uint32_t seed);

  // The shader's pcg hash
  [[nodiscard]] uint32_t particleHash(uint32_t value);

  // Smooth value noise on the unit lattice, one independent channel per component, each in [-1, 1]; the point is
  // clamped to PARTICLE_NOISE_LIMIT. Each channel is keyed by the seed mixed through the hash, so systems with
  // neighboring seeds share no channel.
  [[nodiscard]] glm::vec3 particleNoise(glm::vec3 point,
                                        uint32_t seed);

  // The acceleration at a position: gravity, the constant force and noiseStrength * noise(position * noiseFrequency)
  [[nodiscard]] glm::vec3 particleForceAt(const ParticleForces& forces,
                                          glm::vec3 position);

  // One step of dt seconds to the given age: velocity gains the force, loses drag, then moves the particle scaled by
  // the speed curve at the new age
  [[nodiscard]] ParticleMotion stepParticleMotion(const ParticleForces& forces,
                                                  ParticleMotion motion,
                                                  float dt,
                                                  float age);

  // A step of the update pass: dt seconds from the particle's age
  [[nodiscard]] ParticleMotion advanceParticleMotion(const ParticleForces& forces,
                                                     const ParticleMotion& motion,
                                                     float dt);

  // How many equal sub-steps a spawn's catch-up over age seconds takes: 0 for no age, else up to
  // PARTICLE_CATCH_UP_MAX_STEPS, none longer than 1 / PARTICLE_CATCH_UP_RATE where that fits. Past that (ages over
  // 32 / 120 s) the sub-steps grow, and drag, which depends on the step length, is applied less precisely.
  [[nodiscard]] uint32_t particleCatchUpSteps(float age);

  // A particle spawned age seconds ago, from its spawn state at age 0
  [[nodiscard]] ParticleMotion catchUpParticleMotion(const ParticleForces& forces,
                                                     ParticleMotion motion,
                                                     float age);

  // The matrix that moves live particles from one simulation space to the other (the model, or its inverse to local
  // space), identity for the same space, nullopt when the model cannot be inverted
  [[nodiscard]] std::optional<glm::mat4> particleSpaceConversion(ParticleSimulationSpace from,
                                                                 ParticleSimulationSpace to,
                                                                 const glm::mat4& model);
}

#endif
