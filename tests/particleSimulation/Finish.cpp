#include "Finish.h"
#include "Checks.h"
#include <source/components/assets/AssetManager.h>
#include <source/components/renderingManager/renderer3D/Renderer3D.h>
#include <glm/gtc/matrix_transform.hpp>
#include <string>

namespace {

  constexpr float STEP = 1.0f / 60.0f;
  constexpr uint32_t DURATION_FRAMES = 60;
  constexpr uint32_t LIFETIME_FRAMES = 30;
  constexpr uint32_t FRAMES_IN_FLIGHT = 2;
  constexpr uint32_t DEADLINE = DURATION_FRAMES + LIFETIME_FRAMES + FRAMES_IN_FLIGHT + 2;
  constexpr uint32_t CHECK_FRAME = 120;

  // A few particles at time 0 that die long before the one second duration ends
  vke::ParticleEmitterDescription oneShotDescription()
  {
    vke::ParticleEmitterDescription description;
    description.maxParticles = 8;
    description.duration = 1.0f;
    description.looping = false;
    description.rate = 0.0f;
    description.bursts = { { 0.0f, 5 } };
    description.lifetime = { 0.5f, 0.5f };
    description.speed = { 0.1f, 0.2f };
    description.size = { 0.05f, 0.05f };

    return description;
  }
}

FinishChecks::FinishChecks(vke::AssetManager& assets)
  : m_system(assets.createParticleSystem(oneShotDescription(), 41))
{
}

void FinishChecks::step(const uint32_t frame)
{
  m_system->advance(STEP);

  if (!m_firstFinished && m_system->isFinished())
  {
    m_firstFinished = frame;
  }
}

void FinishChecks::submit(vke::Renderer3D& renderer3D) const
{
  renderer3D.renderParticleSystem(m_system, glm::translate(glm::mat4(1.0f), { 0.0f, 0.0f, 5.0f }));
}

void FinishChecks::check(const uint32_t frame) const
{
  if (frame != CHECK_FRAME)
  {
    return;
  }

  expect(m_firstFinished.has_value(), "a one-shot system submitted every frame finishes");

  if (m_firstFinished)
  {
    expect(*m_firstFinished >= DURATION_FRAMES - 1,
           "it is not finished before its duration (first finished at frame " + std::to_string(*m_firstFinished) + ")");
    expect(*m_firstFinished <= DEADLINE,
           "it finishes within its duration, lifetime and the frames in flight (by frame " + std::to_string(DEADLINE) +
           ")");
  }
}
