#ifndef PARTICLESIMULATION_SORT_H
#define PARTICLESIMULATION_SORT_H

#include <source/components/assets/particleSystems/ParticleSystem.h>
#include <glm/mat4x4.hpp>
#include <glm/vec4.hpp>
#include <cstdint>
#include <memory>
#include <optional>
#include <vector>

namespace vke {
  class AssetManager;
  class Renderer3D;
}

// GPU checks of the per-view particle sort: five systems whose particles stand still in front of the camera, four alpha
// blended (100, 300, 1024 and 2500 particles, so the sort runs over 128, 512, 1024 and 4096 entries, with and without
// dead entries, within one block and across blocks) and one additive. A step's particles are read back together with
// the sorted list the view wrote for it; each list holds exactly the live slots, farthest first by the view matrix the
// step was recorded with, and the additive system has none. A sixth, alpha blended, bursts 700 particles from one point,
// so every key is equal and its list must come back in slot order.
class SortChecks {
public:
  explicit SortChecks(vke::AssetManager& assets);

  // Advances the systems, requests the readbacks and collects them; once per frame before rendering. viewMatrix is the
  // scene view's.
  void step(uint32_t frame,
            const glm::mat4& viewMatrix);

  void check(uint32_t frame) const;

  void submit(vke::Renderer3D& renderer3D) const;

private:
  struct Probe {
    std::shared_ptr<vke::ParticleSystem> system;
    uint32_t count = 0;
    std::optional<std::vector<vke::ParticleSnapshot>> particles;
    std::optional<std::vector<uint32_t>> sorted;
  };

  std::vector<Probe> m_alpha;
  Probe m_additive;
  Probe m_burst;
  glm::vec4 m_depthRow { 0.0f };

  void collect(Probe& probe) const;

  void checkBurst() const;
};

#endif
