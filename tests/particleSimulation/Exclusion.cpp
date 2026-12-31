#include "Exclusion.h"
#include "Checks.h"
#include <source/components/assets/AssetManager.h>
#include <source/components/renderingManager/renderer3D/Renderer3D.h>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/vec4.hpp>
#include <algorithm>
#include <array>
#include <cmath>
#include <string>
#include <utility>

namespace {

  constexpr float STEP = 1.0f / 60.0f;
  constexpr uint32_t PREWARM_REQUEST = 5;
  constexpr uint32_t FREEZE = 120;
  constexpr uint32_t BEFORE_REQUEST = 125;
  constexpr uint32_t SET = 135;
  constexpr uint32_t AFTER_REQUEST = 140;
  constexpr uint32_t REMOVE = 150; // the frozen system runs again from here
  constexpr uint32_t FALLING_REQUEST = 150;
  constexpr uint32_t BACK_REQUEST = 195;
  constexpr uint32_t CHECK_FRAME = 200;

  const glm::vec3 ORIGIN { 0.0f, 0.0f, 8.0f };
  const glm::vec3 ROOM_SIZE { 2.0f, 1.5f, 2.0f };

  vke::ParticleExclusionVolume box(const glm::vec3 offset,
                                   const glm::vec3 size)
  {
    return { .transform = glm::translate(glm::mat4(1.0f), ORIGIN + offset), .size = size };
  }

  vke::ParticleExclusionVolume room()
  {
    return box(glm::vec3(0.0f), ROOM_SIZE);
  }

  // Over one end of the emitter, so that spawns there start inside it
  vke::ParticleExclusionVolume eaves()
  {
    return box({ 1.75f, 2.0f, 0.0f }, { 0.6f, 0.4f, 5.0f });
  }

  // Far thinner than a particle's fall in a step (about 3 cm there), so only its path meets it
  vke::ParticleExclusionVolume sheet()
  {
    return box({ 0.0f, 1.0f, 0.0f }, { ROOM_SIZE.x, 0.001f, ROOM_SIZE.z });
  }

  vke::ParticleExclusionVolume tiltedRoom()
  {
    vke::ParticleExclusionVolume volume = box(glm::vec3(0.0f), { 2.0f, 1.0f, 2.0f });
    volume.transform = glm::rotate(volume.transform, glm::radians(40.0f), { 0.0f, 0.0f, 1.0f });

    return volume;
  }

  // Falls 1.96 m/s^2 from a wide flat box, past the room below within its 3 s life
  vke::ParticleEmitterDescription snowDescription()
  {
    vke::ParticleEmitterDescription description;
    description.maxParticles = 1000;
    description.duration = 5.0f;
    description.rate = 200.0f;
    description.shape.type = vke::ParticleEmitterShape::box;
    description.shape.boxSize = { 4.0f, 0.05f, 4.0f };
    description.lifetime = { 3.0f, 3.0f };
    description.speed = { 0.0f, 0.0f };
    description.size = { 0.05f, 0.05f };
    description.gravityMultiplier = 0.2f;

    return description;
  }

  // The readback's particles whose centers are in the volume, shrunk a little so that a face's rounding cannot count
  size_t countInside(const std::vector<vke::ParticleSnapshot>& particles,
                     vke::ParticleExclusionVolume volume,
                     const glm::mat4& worldFromParticle,
                     const float shrink = 0.999f)
  {
    volume.size *= shrink;
    const glm::mat4 boxFromParticle(vke::particleExclusionFromWorld(volume) * glm::dmat4(worldFromParticle));

    return static_cast<size_t>(std::ranges::count_if(particles, [&boxFromParticle](const vke::ParticleSnapshot& p) {
      return vke::particlePathEntersExclusion(boxFromParticle, p.position, p.position);
    }));
  }

  // World space particles below the room's floor, within its footprint: they fell through it
  size_t countUnderRoom(const std::vector<vke::ParticleSnapshot>& particles)
  {
    return static_cast<size_t>(std::ranges::count_if(particles, [](const vke::ParticleSnapshot& p) {
      const glm::vec3 offset = p.position - ORIGIN;

      return offset.y < -0.5f * ROOM_SIZE.y && std::abs(offset.x) < 0.45f * ROOM_SIZE.x &&
             std::abs(offset.z) < 0.45f * ROOM_SIZE.z;
    }));
  }

  std::string counts(const size_t open,
                     const size_t covered)
  {
    return " (" + std::to_string(open) + " without volumes, " + std::to_string(covered) + " with)";
  }

  // The same seed without volumes puts particles where the covered system has none
  void expectKeptOut(const std::string& what,
                     const size_t open,
                     const size_t covered)
  {
    expect(open > 0 && covered == 0, what + counts(open, covered));
  }
}

ExclusionChecks::ExclusionChecks(vke::AssetManager& assets)
{
  const glm::mat4 above = glm::translate(glm::mat4(1.0f), ORIGIN + glm::vec3(0.0f, 2.0f, 0.0f));
  const glm::mat4 turned = glm::rotate(above, glm::radians(30.0f), { 0.0f, 0.0f, 1.0f });

  vke::ParticleEmitterDescription prewarmed = snowDescription();
  prewarmed.prewarm = true;

  vke::ParticleEmitterDescription local = snowDescription();
  local.space = vke::ParticleSimulationSpace::local;

  for (Subject* subject : subjects())
  {
    subject->model = above;
  }

  for (Subject* subject : { &m_open, &m_covered, &m_tilted, &m_sheltered, &m_frozen })
  {
    subject->system = assets.createParticleSystem(snowDescription(), 51);
  }

  for (Subject* subject : { &m_prewarmedOpen, &m_prewarmed })
  {
    subject->system = assets.createParticleSystem(prewarmed, 52);
  }

  for (Subject* subject : { &m_localOpen, &m_local })
  {
    subject->system = assets.createParticleSystem(local, 53);
    subject->model = turned;
  }

  const std::array volumes { room(), eaves() };
  const std::array tilted { tiltedRoom() };
  const std::array sheets { sheet() };

  m_covered.system->setExclusionVolumes(volumes);
  m_prewarmed.system->setExclusionVolumes(volumes);
  m_local.system->setExclusionVolumes(volumes);
  m_tilted.system->setExclusionVolumes(tilted);
  m_sheltered.system->setExclusionVolumes(sheets);
}

std::vector<ExclusionChecks::Subject*> ExclusionChecks::subjects()
{
  return { &m_open, &m_covered, &m_tilted, &m_sheltered, &m_prewarmedOpen, &m_prewarmed, &m_localOpen, &m_local,
           &m_frozen };
}

void ExclusionChecks::step(const uint32_t frame)
{
  for (const Subject* subject : { &m_open, &m_covered, &m_tilted, &m_sheltered, &m_localOpen, &m_local })
  {
    subject->system->advance(STEP);
  }

  // Only the prewarm step spawns
  m_prewarmedOpen.system->advance(0.0f);
  m_prewarmed.system->advance(0.0f);
  stepFrozen(frame);

  if (frame == PREWARM_REQUEST)
  {
    m_prewarmedOpen.system->requestReadback();
    m_prewarmed.system->requestReadback();
  }

  if (frame == FALLING_REQUEST)
  {
    for (const Subject* subject : { &m_open, &m_covered, &m_tilted, &m_sheltered, &m_localOpen, &m_local })
    {
      subject->system->requestReadback();
    }
  }

  for (Subject* subject : subjects())
  {
    if (auto particles = subject->system->takeReadback())
    {
      subject->readbacks.push_back(std::move(*particles));
    }
  }
}

void ExclusionChecks::stepFrozen(const uint32_t frame)
{
  m_frozen.system->advance(frame < FREEZE || frame >= REMOVE ? STEP : 0.0f);

  if (frame == SET)
  {
    const std::array volumes { room() };
    m_frozen.system->setExclusionVolumes(volumes);
  }

  if (frame == REMOVE)
  {
    m_frozen.system->setExclusionVolumes({});
  }

  if (frame == BEFORE_REQUEST || frame == AFTER_REQUEST || frame == BACK_REQUEST)
  {
    m_frozen.system->requestReadback();
  }
}

void ExclusionChecks::submit(vke::Renderer3D& renderer3D) const
{
  for (const Subject* subject : { &m_open, &m_covered, &m_tilted, &m_sheltered, &m_prewarmedOpen, &m_prewarmed,
                                  &m_localOpen, &m_local, &m_frozen })
  {
    renderer3D.renderParticleSystem(subject->system, subject->model);
  }
}

void ExclusionChecks::check(const uint32_t frame) const
{
  if (frame != CHECK_FRAME)
  {
    return;
  }

  checkFalling();
  checkFrozen();
}

void ExclusionChecks::checkFalling() const
{
  bool read = true;

  for (const Subject* subject : { &m_open, &m_covered, &m_tilted, &m_sheltered, &m_prewarmedOpen, &m_prewarmed,
                                  &m_localOpen, &m_local })
  {
    read = read && subject->readbacks.size() == 1 && !subject->readbacks[0].empty();
  }

  expect(read, "the exclusion systems' readbacks arrive with live particles");

  if (!read)
  {
    return;
  }

  const glm::mat4 world(1.0f);
  const auto& open = m_open.readbacks[0];
  const auto& covered = m_covered.readbacks[0];
  const auto& prewarmedOpen = m_prewarmedOpen.readbacks[0];
  const auto& prewarmed = m_prewarmed.readbacks[0];

  expectKeptOut("no particle is in an excluded room", countInside(open, room(), world),
                countInside(covered, room(), world));
  expectKeptOut("none gets through it to below", countUnderRoom(open), countUnderRoom(covered));
  expectKeptOut("none spawns into a volume over the emitter", countInside(open, eaves(), world),
                countInside(covered, eaves(), world));
  expect(covered.size() > 100 && covered.size() < open.size(), "particles outside the volumes still live" +
         counts(open.size(), covered.size()));
  expectKeptOut("a rotated box keeps them out", countInside(open, tiltedRoom(), world),
                countInside(m_tilted.readbacks[0], tiltedRoom(), world));
  expectKeptOut("a sheet thinner than a step stops what falls on it", countUnderRoom(open),
                countUnderRoom(m_sheltered.readbacks[0]));
  expectKeptOut("a prewarm leaves none in the room", countInside(prewarmedOpen, room(), world),
                countInside(prewarmed, room(), world));
  expectKeptOut("nor any its catch-up carried through", countUnderRoom(prewarmedOpen), countUnderRoom(prewarmed));
  expectKeptOut("a local space system under a turned model keeps them out",
                countInside(m_localOpen.readbacks[0], room(), m_localOpen.model),
                countInside(m_local.readbacks[0], room(), m_local.model));
}

void ExclusionChecks::checkFrozen() const
{
  const auto& readbacks = m_frozen.readbacks;

  expect(readbacks.size() == 3, "the frozen system's three readbacks arrive");

  if (readbacks.size() != 3)
  {
    return;
  }

  const glm::mat4 world(1.0f);
  const size_t before = countInside(readbacks[0], room(), world, 1.0f);
  const size_t after = countInside(readbacks[1], room(), world);

  expectKeptOut("volumes set on a frozen system kill what is inside", before, after);
  expect(readbacks[1].size() == readbacks[0].size() - before, "and nothing else (" +
         std::to_string(readbacks[0].size()) + " particles, " + std::to_string(before) + " inside, " +
         std::to_string(readbacks[1].size()) + " left)");
  expect(countInside(readbacks[2], room(), world) > 0, "without volumes particles enter the room again");
}
