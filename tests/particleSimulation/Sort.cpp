#include "Sort.h"
#include "Checks.h"
#include "../common/testConfig.h"
#include <source/components/assets/AssetManager.h>
#include <source/components/renderingManager/RenderingManager.h>
#include <source/components/renderingManager/View.h>
#include <source/components/renderingManager/renderer3D/Renderer3D.h>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/vec3.hpp>
#include <algorithm>
#include <array>
#include <cmath>
#include <string>
#include <utility>

namespace {

  constexpr float STEP = 1.0f / 60.0f;
  constexpr uint32_t REQUEST_FRAME = 20;
  constexpr uint32_t CHECK_FRAME = 60;
  constexpr float DEPTH_SLACK = 1e-4f; // the GPU's rounding of the depth against the CPU's
  constexpr uint32_t BURST_COUNT = 700; // across two blocks, so the global steps and merges compare equal keys too
  constexpr uint32_t SEED = 31;
  constexpr std::array<uint32_t, 4> ALPHA_COUNTS { 100, 300, 1024, 2500 };

  // Beyond the probes, looking back at the scene view's camera at the origin
  const glm::vec3 BACK_POSITION { 0.0f, 0.0f, 10.0f };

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

  glm::vec4 depthRowOf(const glm::mat4& viewMatrix)
  {
    return { viewMatrix[0][2], viewMatrix[1][2], viewMatrix[2][2], viewMatrix[3][2] };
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

SortChecks::SortChecks(vke::AssetManager& assets,
                       vke::RenderingManager& rendering)
  : m_rendering(rendering)
{
  uint32_t seed = SEED;

  for (const uint32_t count : ALPHA_COUNTS)
  {
    m_alpha.push_back({ assets.createParticleSystem(probeDescription(count, vke::ParticleBlend::alpha), seed),
                        count });
    m_back.push_back({ assets.createParticleSystem(probeDescription(count, vke::ParticleBlend::alpha), seed++),
                       count });
  }

  m_additive = { assets.createParticleSystem(probeDescription(300, vke::ParticleBlend::additive), seed++), 300 };
  m_burst = { assets.createParticleSystem(burstDescription(), seed), BURST_COUNT };

  // Created after the scene view, so it sorts the systems second in every frame
  m_backView = m_rendering.createView(testView({ .name = "Back View" }));
  m_backView->setCameraParameters(BACK_POSITION, glm::lookAt(BACK_POSITION, glm::vec3(0.0f), { 0.0f, 1.0f, 0.0f }));
}

void SortChecks::collect(Probe& probe)
{
  if (std::optional<std::vector<vke::ParticleSnapshot>> particles = probe.system->takeReadback())
  {
    probe.particles = std::move(particles);
    probe.sorted = probe.system->takeSortReadback();
  }
}

void SortChecks::step(const uint32_t frame,
                      const vke::View& sceneView)
{
  if (frame == CHECK_FRAME + 1)
  {
    m_rendering.destroyView(m_backView);
  }

  std::vector<std::pair<Probe*, vke::ViewMask>> probes { { &m_additive, vke::ViewMask::all() },
                                                         { &m_burst, vke::ViewMask::all() } };

  for (Probe& probe : m_alpha)
  {
    probes.emplace_back(&probe, vke::ViewMask::all());
  }

  for (Probe& probe : m_back)
  {
    probes.emplace_back(&probe, m_backView->getViewMask());
  }

  for (const auto& [probe, views] : probes)
  {
    probe->system->advance(STEP);

    if (frame == REQUEST_FRAME)
    {
      probe->system->requestReadback();
      probe->system->requestSortReadback(views);
    }

    collect(*probe);
  }

  if (frame == REQUEST_FRAME)
  {
    m_depthRow = depthRowOf(sceneView.getViewMatrix());
    m_backDepthRow = depthRowOf(m_backView->getViewMatrix());
    m_backViewRendered = m_backView->getExtent().width > 0 && m_backView->getExtent().height > 0;
  }
}

void SortChecks::submit(vke::Renderer3D& renderer3D) const
{
  const glm::mat4 model = glm::translate(glm::mat4(1.0f), { 0.0f, 0.0f, 5.0f });

  renderer3D.renderParticleSystem(m_additive.system, model);
  renderer3D.renderParticleSystem(m_burst.system, model);

  for (const std::vector<Probe>* probes : { &m_alpha, &m_back })
  {
    for (const Probe& probe : *probes)
    {
      renderer3D.renderParticleSystem(probe.system, model);
    }
  }
}

void SortChecks::checkFront() const
{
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
}

void SortChecks::checkBack() const
{
  for (const Probe& probe : m_back)
  {
    const std::string name = "the back view's sorted list of " + std::to_string(probe.count) + " particles";
    const bool read = probe.particles && probe.sorted;

    expect(read && probe.particles->size() == probe.count, name + " arrives with every particle alive");

    if (!read)
    {
      continue;
    }

    std::vector<uint32_t> slots = slotsOf(*probe.particles);
    std::vector<uint32_t> sorted = *probe.sorted;
    const size_t outOfOrder = inversions(*probe.particles, sorted, m_backDepthRow);
    const size_t againstScene = inversions(*probe.particles, sorted, m_depthRow);

    std::ranges::sort(slots);
    std::ranges::sort(sorted);

    expect(slots == sorted, name + " holds each live slot once");
    expect(outOfOrder == 0, name + " runs far to near by the back view's depth (" + std::to_string(outOfOrder) +
                            " pairs out of order)");
    expect(againstScene > (probe.count - 1) / 2, name + " is not the scene view's order (" +
                                                 std::to_string(againstScene) + " of " +
                                                 std::to_string(probe.count - 1) + " pairs reversed)");
  }
}

void SortChecks::check(const uint32_t frame) const
{
  if (frame != CHECK_FRAME)
  {
    return;
  }

  // A back view without area is not rendered, so it sorts nothing
  expect(m_backViewRendered, "the back view is rendered when the sorted lists are requested");

  checkFront();
  checkBack();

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
