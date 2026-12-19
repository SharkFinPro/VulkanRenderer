#include "Sort.h"
#include "Checks.h"
#include <source/components/assets/AssetManager.h>
#include <source/components/renderingManager/renderer3D/Renderer3D.h>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/vec3.hpp>
#include <algorithm>
#include <cmath>
#include <string>
#include <utility>

namespace {

  constexpr float STEP = 1.0f / 60.0f;
  constexpr uint32_t REQUEST_FRAME = 20;
  constexpr uint32_t CHECK_FRAME = 60;
  constexpr float DEPTH_SLACK = 1e-4f; // the GPU's rounding of the depth against the CPU's
  constexpr uint32_t BURST_COUNT = 700; // across two blocks, so the global steps and merges compare equal keys too

  // Every particle spawns at once inside a sphere and stays there, so the readback and the sort see the same positions
  vke::ParticleEmitterDescription probeDescription(const uint32_t count,
                                                   const vke::ParticleBlend blend)
  {
    vke::ParticleEmitterDescription description;
    description.maxParticles = count;
    description.duration = 1.0f;
    description.looping = false;
    description.rate = 0.0f;
    description.bursts = { { 0.0f, count } };
    description.lifetime = { 100.0f, 100.0f };
    description.speed = { 0.0f, 0.0f };
    description.size = { 0.05f, 0.05f };
    description.shape.type = vke::ParticleEmitterShape::sphere;
    description.shape.radius = 1.5f;
    description.blend = blend;

    return description;
  }

  // A burst from one point that stays there: every particle at one depth, so only the slot orders them
  vke::ParticleEmitterDescription burstDescription()
  {
    vke::ParticleEmitterDescription description = probeDescription(BURST_COUNT, vke::ParticleBlend::alpha);
    description.shape.type = vke::ParticleEmitterShape::point;

    return description;
  }

  float viewDepth(const glm::vec4& row,
                  const glm::vec3& position)
  {
    return row.x * position.x + row.y * position.y + row.z * position.z + row.w;
  }

  // The slots of the particles in slot order, which the sort must not just return
  std::vector<uint32_t> slotsOf(const std::vector<vke::ParticleSnapshot>& particles)
  {
    std::vector<uint32_t> slots;

    for (const vke::ParticleSnapshot& particle : particles)
    {
      slots.push_back(particle.slot);
    }

    return slots;
  }

  size_t inversions(const std::vector<vke::ParticleSnapshot>& particles,
                    const std::vector<uint32_t>& sorted,
                    const glm::vec4& row)
  {
    std::vector<float> depthBySlot;

    for (const vke::ParticleSnapshot& particle : particles)
    {
      if (particle.slot >= depthBySlot.size())
      {
        depthBySlot.resize(particle.slot + 1, 0.0f);
      }

      depthBySlot[particle.slot] = viewDepth(row, particle.position);
    }

    size_t count = 0;

    for (size_t i = 1; i < sorted.size(); ++i)
    {
      count += depthBySlot[sorted[i]] < depthBySlot[sorted[i - 1]] - DEPTH_SLACK ? 1 : 0;
    }

    return count;
  }
}

SortChecks::SortChecks(vke::AssetManager& assets)
{
  uint32_t seed = 31;

  for (const uint32_t count : { 100u, 300u, 1024u, 2500u })
  {
    m_alpha.push_back({ assets.createParticleSystem(probeDescription(count, vke::ParticleBlend::alpha), seed++),
                        count });
  }

  m_additive = { assets.createParticleSystem(probeDescription(300, vke::ParticleBlend::additive), seed++), 300 };
  m_burst = { assets.createParticleSystem(burstDescription(), seed), BURST_COUNT };
}

void SortChecks::collect(Probe& probe) const
{
  if (std::optional<std::vector<vke::ParticleSnapshot>> particles = probe.system->takeReadback())
  {
    probe.particles = std::move(particles);
    probe.sorted = probe.system->takeSortReadback();
  }
}

void SortChecks::step(const uint32_t frame,
                      const glm::mat4& viewMatrix)
{
  std::vector<Probe*> probes { &m_additive, &m_burst };

  for (Probe& probe : m_alpha)
  {
    probes.push_back(&probe);
  }

  for (Probe* probe : probes)
  {
    probe->system->advance(STEP);

    if (frame == REQUEST_FRAME)
    {
      probe->system->requestReadback();
      probe->system->requestSortReadback();
    }

    collect(*probe);
  }

  if (frame == REQUEST_FRAME)
  {
    m_depthRow = { viewMatrix[0][2], viewMatrix[1][2], viewMatrix[2][2], viewMatrix[3][2] };
  }
}

void SortChecks::submit(vke::Renderer3D& renderer3D) const
{
  const glm::mat4 model = glm::translate(glm::mat4(1.0f), { 0.0f, 0.0f, 5.0f });

  renderer3D.renderParticleSystem(m_additive.system, model);
  renderer3D.renderParticleSystem(m_burst.system, model);

  for (const Probe& probe : m_alpha)
  {
    renderer3D.renderParticleSystem(probe.system, model);
  }
}

void SortChecks::check(const uint32_t frame) const
{
  if (frame != CHECK_FRAME)
  {
    return;
  }

  for (const Probe& probe : m_alpha)
  {
    const std::string name = "the sorted list of " + std::to_string(probe.count) + " particles";
    const bool read = probe.particles && probe.sorted;

    expect(read && probe.particles->size() == probe.count, name + " arrives with every particle alive");

    if (!read)
    {
      continue;
    }

    std::vector<uint32_t> slots = slotsOf(*probe.particles);
    std::vector<uint32_t> sorted = *probe.sorted;
    const size_t outOfOrder = inversions(*probe.particles, sorted, m_depthRow);
    const bool inSlotOrder = std::ranges::is_sorted(sorted);

    std::ranges::sort(slots);
    std::ranges::sort(sorted);

    expect(slots == sorted, name + " holds each live slot once");
    expect(outOfOrder == 0, name + " runs far to near by the view's depth (" + std::to_string(outOfOrder) +
                            " pairs out of order)");
    expect(!inSlotOrder || probe.count == 1, name + " is not just the slot order");
  }

  expect(m_additive.particles && !m_additive.particles->empty() && !m_additive.sorted,
         "an additive system's particles are read back and it has no sorted list");

  checkBurst();
}

// Slot order is what the tie-break guarantees. Without it the list keeps the alive list's order, which the update
// pass's atomics leave out of slot order in practice, though not by guarantee.
void SortChecks::checkBurst() const
{
  const bool burstRead = m_burst.particles && m_burst.sorted && m_burst.sorted->size() == BURST_COUNT;

  expect(burstRead && std::ranges::is_sorted(*m_burst.sorted) &&
         std::ranges::adjacent_find(*m_burst.sorted) == m_burst.sorted->end(),
         "a burst from one point, all at one depth, is sorted by slot");
}
