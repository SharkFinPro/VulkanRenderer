#include "Bounds.h"
#include "Checks.h"
#include <source/components/assets/AssetManager.h>
#include <source/components/renderingManager/renderer3D/Renderer3D.h>
#include <glm/geometric.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/vec4.hpp>
#include <glm/vector_relational.hpp>
#include <algorithm>
#include <array>
#include <string>
#include <utility>

namespace {

  constexpr float STEP = 1.0f / 60.0f;
  constexpr uint32_t BLOCK = 8;       // frames per draw count block: even and odd frames alike
  constexpr uint32_t NEITHER = 140;   // first frame of the block with no probe, then the visible and behind blocks
  constexpr uint32_t VISIBLE = NEITHER + BLOCK;
  constexpr uint32_t BEHIND = VISIBLE + BLOCK;
  constexpr uint32_t NEITHER_AGAIN = BEHIND + BLOCK;
  constexpr uint32_t CHECK_FRAME = 190;
  constexpr std::array<uint32_t, 3> REQUEST_FRAMES { 30, 80, 130 };

  // The camera sits at the origin looking along +z
  const glm::vec3 VISIBLE_POSITION { 0.0f, 0.0f, 10.0f };
  const glm::vec3 BEHIND_POSITION { 0.0f, 0.0f, -10.0f };

  // Spawns on a sphere around the moving emitter and spreads under every force
  vke::ParticleEmitterDescription movingDescription()
  {
    vke::ParticleEmitterDescription description;
    description.maxParticles = 2000;
    description.duration = 1.0f;
    description.looping = true;
    description.rate = 200.0f;
    description.shape.type = vke::ParticleEmitterShape::sphere;
    description.shape.radius = 0.3f;
    description.lifetime = { 1.0f, 2.0f };
    description.speed = { 1.0f, 2.0f };
    description.gravityMultiplier = 0.3f;
    description.drag = 0.4f;
    description.noiseStrength = 1.5f;
    description.speedOverLife = { { 0.0f, 1.0f }, { 1.0f, 0.5f } };

    return description;
  }

  // One particle that never moves and outlives the script, so its bounds are a small box around the emitter
  vke::ParticleEmitterDescription probeDescription()
  {
    vke::ParticleEmitterDescription description;
    description.maxParticles = 1;
    description.duration = 1.0f;
    description.looping = false;
    description.rate = 0.0f;
    description.bursts = { { 0.0f, 1 } };
    description.lifetime = { 1000.0f, 1000.0f };
    description.speed = { 0.0f, 0.0f };
    description.size = { 0.1f, 0.1f };

    return description;
  }

  bool inside(const vke::AABB& bounds,
              const glm::vec3& point)
  {
    const glm::vec3 slack(1e-3f * (1.0f + glm::length(point)));

    return glm::all(glm::greaterThanEqual(point, bounds.min - slack)) &&
           glm::all(glm::lessThanEqual(point, bounds.max + slack));
  }
}

BoundsChecks::BoundsChecks(vke::AssetManager& assets)
  : m_moving(assets.createParticleSystem(movingDescription(), 21)),
    m_visible(assets.createParticleSystem(probeDescription(), 22)),
    m_behind(assets.createParticleSystem(probeDescription(), 23))
{
}

void BoundsChecks::step(const uint32_t frame)
{
  m_model = glm::scale(glm::translate(glm::mat4(1.0f), { -4.0f + 0.05f * static_cast<float>(frame), 1.0f, 6.0f }),
                       glm::vec3 { 1.5f });

  for (const auto& system : { m_moving, m_visible, m_behind })
  {
    system->advance(STEP);
  }

  // As a host's color slider would: a change the bound does not read keeps the probe behind the camera culled
  if (frame >= BEHIND && frame < BEHIND + BLOCK)
  {
    vke::ParticleEmitterDescription description = probeDescription();
    description.colorOverLife = { { 0.0f, glm::vec4(1.0f, 0.1f * static_cast<float>(frame - BEHIND), 0.0f, 1.0f) } };

    m_behind->setDescription(description);
  }

  if (std::ranges::find(REQUEST_FRAMES, frame) != REQUEST_FRAMES.end())
  {
    m_moving->requestReadback();
  }

  if (std::optional<Particles> particles = m_moving->takeReadback())
  {
    m_readbacks.push_back(std::move(*particles));
  }
}

void BoundsChecks::submit(vke::Renderer3D& renderer3D,
                          const uint32_t frame) const
{
  renderer3D.renderParticleSystem(m_moving, m_model);

  if (frame >= VISIBLE && frame < VISIBLE + BLOCK)
  {
    renderer3D.renderParticleSystem(m_visible, glm::translate(glm::mat4(1.0f), VISIBLE_POSITION));
  }

  if (frame >= BEHIND && frame < BEHIND + BLOCK)
  {
    renderer3D.renderParticleSystem(m_behind, glm::translate(glm::mat4(1.0f), BEHIND_POSITION));
  }
}

void BoundsChecks::afterRender(const uint32_t frame,
                               const vke::FrameStatistics& statistics)
{
  if (std::ranges::find(REQUEST_FRAMES, frame) != REQUEST_FRAMES.end())
  {
    m_bounds.push_back(m_moving->getWorldBounds());
  }

  if (statistics.frameNumber != 0)
  {
    m_drawCalls[statistics.frameNumber] = statistics.commands.drawCalls;
  }
}

void BoundsChecks::check(const uint32_t frame) const
{
  if (frame != CHECK_FRAME)
  {
    return;
  }

  checkMovingBounds();
  checkCulling();
}

void BoundsChecks::checkMovingBounds() const
{
  const bool read = m_readbacks.size() == REQUEST_FRAMES.size() && m_bounds.size() == REQUEST_FRAMES.size();

  expect(read, "the moving system's readbacks arrive (" + std::to_string(m_readbacks.size()) + ")");

  if (!read)
  {
    return;
  }

  for (size_t i = 0; i < m_readbacks.size(); ++i)
  {
    const std::string name = "readback " + std::to_string(i) + " (" + std::to_string(m_readbacks[i].size()) +
                             " particles)";

    expect(m_bounds[i].has_value() && m_readbacks[i].size() > 50, name + " has particles and the system has bounds");

    if (!m_bounds[i] || m_readbacks[i].empty())
    {
      continue;
    }

    const vke::AABB& bounds = *m_bounds[i];

    expect(std::ranges::all_of(m_readbacks[i], [&bounds](const vke::ParticleSnapshot& particle) {
      return inside(bounds, particle.position);
    }), name + " lies inside the system's world bounds");
  }
}

std::optional<uint32_t> BoundsChecks::drawCallsOf(const uint32_t first) const
{
  uint32_t total = 0;

  for (uint32_t frame = first; frame < first + BLOCK; ++frame)
  {
    // The first render() is frame number 1
    const auto found = m_drawCalls.find(frame + 1);

    if (found == m_drawCalls.end())
    {
      return std::nullopt;
    }

    total += found->second;
  }

  return total;
}

void BoundsChecks::checkCulling() const
{
  const std::optional<uint32_t> neither = drawCallsOf(NEITHER);
  const std::optional<uint32_t> visible = drawCallsOf(VISIBLE);
  const std::optional<uint32_t> behind = drawCallsOf(BEHIND);
  const std::optional<uint32_t> neitherAgain = drawCallsOf(NEITHER_AGAIN);

  expect(neither && visible && behind && neitherAgain, "the draw calls of the culling frames were published");

  if (!neither || !visible || !behind || !neitherAgain)
  {
    return;
  }

  expect(*neitherAgain == *neither, "the frames without a probe draw alike (" + std::to_string(*neither) + " and " +
                                    std::to_string(*neitherAgain) + " draw calls in " + std::to_string(BLOCK) +
                                    " frames)");
  expect(*visible == *neither + BLOCK, "a probe in front of the camera adds one draw call a frame (" +
                                       std::to_string(*visible) + " against " + std::to_string(*neither) + ")");
  expect(*behind == *neither, "a probe behind the camera is not drawn (" + std::to_string(*behind) + " against " +
                              std::to_string(*neither) + ")");
}
