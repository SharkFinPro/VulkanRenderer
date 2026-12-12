#include "Motion.h"
#include "Checks.h"
#include <source/components/assets/AssetManager.h>
#include <source/components/assets/particleSystems/ParticleMotion.h>
#include <source/components/renderingManager/renderer3D/Renderer3D.h>
#include <glm/geometric.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/matrix.hpp>
#include <algorithm>
#include <array>
#include <cmath>
#include <optional>
#include <string>
#include <utility>

namespace {

  constexpr float STEP = 1.0f / 60.0f;
  constexpr float FIRST_STEP = 0.5f; // the forced system's first step, so its spawns catch up over up to 0.5 s
  constexpr uint32_t CHECK_FRAME = 75;

  // One burst at time 0, then nothing: every particle is accounted for
  vke::ParticleEmitterDescription burst(const uint32_t count)
  {
    vke::ParticleEmitterDescription description;
    description.maxParticles = count;
    description.duration = 1.0f;
    description.looping = false;
    description.rate = 0.0f;
    description.bursts = { { 0.0f, count } };
    description.lifetime = { 100.0f, 100.0f };
    description.speed = { 1.0f, 1.0f };

    return description;
  }

  // Every particle starts at the emitter, moving up at the same speed
  vke::ParticleEmitterDescription upward(const uint32_t count)
  {
    vke::ParticleEmitterDescription description = burst(count);
    description.shape.type = vke::ParticleEmitterShape::cone;
    description.shape.radius = 0.0f;
    description.shape.coneAngle = 0.0f;

    return description;
  }

  const std::array<vke::ParticleCurveKey, 2> SLOWING { { { 0.0f, 1.0f }, { 1.0f, 0.2f } } };

  vke::ParticleEmitterDescription forcedDescription(const vke::ParticleSimulationSpace space =
                                                     vke::ParticleSimulationSpace::world)
  {
    vke::ParticleEmitterDescription description = upward(64);
    description.space = space;
    description.lifetime = { 5.0f, 5.0f };
    description.speed = { 2.0f, 2.0f };
    description.gravityMultiplier = 0.05f;
    description.constantForce = { 0.3f, 0.0f, 0.0f };
    description.drag = 0.8f;
    description.speedOverLife.assign(SLOWING.begin(), SLOWING.end());
    description.noiseStrength = 2.0f;
    description.noiseFrequency = 0.7f;

    return description;
  }

  vke::ParticleEmitterDescription switcherDescription(const vke::ParticleSimulationSpace space)
  {
    vke::ParticleEmitterDescription description = burst(50);
    description.shape.type = vke::ParticleEmitterShape::sphere;
    description.shape.radius = 0.5f;
    description.speed = { 0.5f, 1.0f };
    description.space = space;

    return description;
  }

  bool near(const glm::vec3& actual,
            const glm::vec3& expected)
  {
    return glm::length(actual - expected) <= 2e-3f * (1.0f + glm::length(expected));
  }

  vke::ParticleMotion motionOf(const vke::ParticleSnapshot& particle)
  {
    return { particle.position, particle.age, particle.velocity, particle.lifetime };
  }

  const vke::ParticleSnapshot* findSlot(const std::vector<vke::ParticleSnapshot>& particles,
                                        const uint32_t slot)
  {
    const auto found = std::ranges::find(particles, slot, &vke::ParticleSnapshot::slot);

    return found == particles.end() ? nullptr : &*found;
  }

  // Whole steps of STEP between two readbacks of one particle
  int stepsBetween(const vke::ParticleSnapshot& earlier,
                   const vke::ParticleSnapshot& later)
  {
    return static_cast<int>(std::lround((later.age - earlier.age) / STEP));
  }

  // Every particle of later is in earlier and matches what the mirror steps it to from there
  bool followsMirror(const std::vector<vke::ParticleSnapshot>& earlier,
                     const std::vector<vke::ParticleSnapshot>& later,
                     const vke::ParticleForces& forces)
  {
    return std::ranges::all_of(later, [&](const vke::ParticleSnapshot& particle) {
      const vke::ParticleSnapshot* before = findSlot(earlier, particle.slot);

      if (!before)
      {
        return false;
      }

      vke::ParticleMotion motion = motionOf(*before);

      for (int i = stepsBetween(*before, particle); i > 0; --i)
      {
        motion = vke::advanceParticleMotion(forces, motion, STEP);
      }

      return near(particle.position, motion.position) && near(particle.velocity, motion.velocity);
    });
  }

  // Every particle of later is in earlier, moved by conversion and then steps without forces
  bool converted(const std::vector<vke::ParticleSnapshot>& earlier,
                 const std::vector<vke::ParticleSnapshot>& later,
                 const glm::mat4& conversion)
  {
    return !later.empty() && later.size() == earlier.size() &&
           std::ranges::all_of(later, [&](const vke::ParticleSnapshot& particle) {
             const vke::ParticleSnapshot* before = findSlot(earlier, particle.slot);

             if (!before)
             {
               return false;
             }

             const glm::vec3 velocity = glm::mat3(conversion) * before->velocity;
             const glm::vec3 position = glm::vec3(conversion * glm::vec4(before->position, 1.0f)) +
                                        velocity * (static_cast<float>(stepsBetween(*before, particle)) * STEP);

             return near(particle.position, position) && near(particle.velocity, velocity);
           });
  }
}

MotionChecks::MotionChecks(vke::AssetManager& assets)
  : m_forced {
      assets.createParticleSystem(forcedDescription(), 11),
      glm::scale(glm::translate(glm::mat4(1.0f), { -2.0f, 1.0f, 6.0f }), glm::vec3 { 1.5f }),
      {}
    },
    m_scaled {
      assets.createParticleSystem(upward(8), 12),
      glm::scale(glm::translate(glm::mat4(1.0f), { 2.0f, 0.0f, 6.0f }), glm::vec3 { 2.0f }),
      {}
    },
    m_switcher {
      assets.createParticleSystem(switcherDescription(vke::ParticleSimulationSpace::world), 13),
      glm::scale(glm::rotate(glm::translate(glm::mat4(1.0f), { 3.0f, 0.0f, 5.0f }), 0.7f, { 0.0f, 1.0f, 0.0f }),
                 glm::vec3 { 1.5f }),
      {}
    },
    m_forcedLocal {
      assets.createParticleSystem(forcedDescription(vke::ParticleSimulationSpace::local), 14),
      glm::scale(glm::translate(glm::mat4(1.0f), { -3.0f, 1.0f, 6.0f }), glm::vec3 { 1.5f }),
      {}
    },
    m_singular {
      assets.createParticleSystem(switcherDescription(vke::ParticleSimulationSpace::world), 15),
      glm::scale(glm::translate(glm::mat4(1.0f), { 0.0f, -1.0f, 5.0f }), glm::vec3 { 1.0f, 0.0f, 1.0f }),
      {}
    }
{
}

void MotionChecks::step(const uint32_t frame)
{
  m_forced.system->advance(frame == 0 ? FIRST_STEP : STEP);
  m_scaled.system->advance(STEP);
  m_switcher.system->advance(STEP);
  m_forcedLocal.system->advance(frame == 0 ? FIRST_STEP : STEP);
  m_singular.system->advance(STEP);

  if (frame == 50)
  {
    m_switcher.system->setDescription(switcherDescription(vke::ParticleSimulationSpace::local));
    m_singular.system->setDescription(switcherDescription(vke::ParticleSimulationSpace::local));
  }

  if (frame == 61)
  {
    m_switcher.system->setDescription(switcherDescription(vke::ParticleSimulationSpace::world));
  }

  requestReadbacks(frame);

  for (Checked* checked : { &m_forced, &m_scaled, &m_switcher, &m_forcedLocal, &m_singular })
  {
    if (std::optional<std::vector<vke::ParticleSnapshot>> particles = checked->system->takeReadback())
    {
      checked->readbacks.push_back(std::move(*particles));
    }
  }
}

void MotionChecks::requestReadbacks(const uint32_t frame) const
{
  // The forced system after its catch-up and 40 steps later; the switcher in world space, in local space, and back
  constexpr std::array<uint32_t, 2> forcedFrames { 0, 40 };
  constexpr std::array<uint32_t, 4> switcherFrames { 49, 51, 60, 62 };

  if (std::ranges::find(forcedFrames, frame) != forcedFrames.end())
  {
    m_forced.system->requestReadback();
  }

  if (std::ranges::find(switcherFrames, frame) != switcherFrames.end())
  {
    m_switcher.system->requestReadback();
  }

  if (frame == 0)
  {
    m_scaled.system->requestReadback();
    m_forcedLocal.system->requestReadback();
  }

  if (frame == 49 || frame == 51)
  {
    m_singular.system->requestReadback();
  }
}

void MotionChecks::check(const uint32_t frame) const
{
  if (frame != CHECK_FRAME)
  {
    return;
  }

  checkForced();
  checkScaled();
  checkSwitch();
  checkForcedLocal();
  checkSingular();
}

void MotionChecks::submit(vke::Renderer3D& renderer3D) const
{
  for (const Checked* checked : { &m_forced, &m_scaled, &m_switcher, &m_forcedLocal, &m_singular })
  {
    renderer3D.renderParticleSystem(checked->system, checked->model);
  }
}

void MotionChecks::checkForced() const
{
  const bool read = m_forced.readbacks.size() == 2 && m_forced.readbacks[0].size() == 64 &&
                    m_forced.readbacks[1].size() == 64;

  expect(read, "the forced system's two readbacks hold all 64 particles");

  if (!read)
  {
    return;
  }

  const vke::ParticleEmitterDescription description = forcedDescription();
  const vke::ParticleForces forces = vke::particleForces(description, 11);

  const vke::ParticleMotion spawned {
    .position = glm::vec3(m_forced.model * glm::vec4(0.0f, 0.0f, 0.0f, 1.0f)),
    .velocity = glm::mat3(m_forced.model) * glm::vec3(0.0f, 2.0f, 0.0f),
    .lifetime = 5.0f
  };

  const bool caughtUp = std::ranges::all_of(m_forced.readbacks[0], [&](const vke::ParticleSnapshot& particle) {
    const vke::ParticleMotion expected = vke::catchUpParticleMotion(forces, spawned, particle.age);

    return near(particle.position, expected.position) && near(particle.velocity, expected.velocity);
  });

  expect(caughtUp, "a spawn's catch-up matches the mirror, with drag, speed curve, noise and the model's scale");
  expect(followsMirror(m_forced.readbacks[0], m_forced.readbacks[1], forces),
         "40 frame steps match the mirror, with every force");

  vke::ParticleForces quiet = forces;
  quiet.noiseStrength = 0.0f;

  expect(!followsMirror(m_forced.readbacks[0], m_forced.readbacks[1], quiet), "the noise force moves the particles");
}

void MotionChecks::checkScaled() const
{
  const glm::vec3 expected = glm::mat3(m_scaled.model) * glm::vec3(0.0f, 1.0f, 0.0f);

  const bool scaled = m_scaled.readbacks.size() == 1 && m_scaled.readbacks[0].size() == 8 &&
                      std::ranges::all_of(m_scaled.readbacks[0], [&expected](const vke::ParticleSnapshot& particle) {
                        return near(particle.velocity, expected);
                      });

  expect(scaled, "a world-space spawn's speed scales with the model (speed 1 at scale 2 is 2)");
}

void MotionChecks::checkSwitch() const
{
  const std::vector<Particles>& readbacks = m_switcher.readbacks;

  expect(readbacks.size() == 4, "the switcher's four readbacks arrive (" + std::to_string(readbacks.size()) + ")");

  if (readbacks.size() != 4)
  {
    return;
  }

  expect(converted(readbacks[0], readbacks[1], glm::inverse(m_switcher.model)),
         "switching to local space converts every live particle by the model's inverse");
  expect(converted(readbacks[2], readbacks[3], m_switcher.model),
         "switching back to world space converts every live particle by the model");
}

void MotionChecks::checkForcedLocal() const
{
  const vke::ParticleEmitterDescription description = forcedDescription(vke::ParticleSimulationSpace::local);
  const vke::ParticleForces forces = vke::particleForces(description, 14);
  const vke::ParticleMotion spawned { .velocity = { 0.0f, 2.0f, 0.0f }, .lifetime = 5.0f };

  const bool caughtUp = m_forcedLocal.readbacks.size() == 1 && m_forcedLocal.readbacks[0].size() == 64 &&
                        std::ranges::all_of(m_forcedLocal.readbacks[0], [&](const vke::ParticleSnapshot& particle) {
                          const vke::ParticleMotion expected = vke::catchUpParticleMotion(forces, spawned,
                                                                                          particle.age);

                          return near(particle.position, expected.position) &&
                                 near(particle.velocity, expected.velocity);
                        });

  expect(caughtUp, "a local-space spawn's catch-up matches the mirror, untouched by the model");
}

void MotionChecks::checkSingular() const
{
  const std::vector<Particles>& readbacks = m_singular.readbacks;

  expect(readbacks.size() == 2 && readbacks[0].size() == 50 && readbacks[1].empty(),
         "a switch to local space under a model with no inverse clears the particles");
}
