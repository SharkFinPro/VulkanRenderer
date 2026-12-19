#ifndef PARTICLESIMULATION_SORT_H
#define PARTICLESIMULATION_SORT_H

#include <source/components/assets/particleSystems/ParticleSystem.h>
#include <glm/vec4.hpp>
#include <cstdint>
#include <memory>
#include <optional>
#include <vector>

namespace vke {
  class AssetManager;
  class Renderer3D;
  class RenderingManager;
  class View;
}

// GPU checks of the per-view particle sort: five systems whose particles stand still in front of the scene view's
// camera, four alpha blended (100, 300, 1024 and 2500 particles, so the sort runs over 128, 512, 1024 and 4096 entries,
// with and without dead entries, within one block and across blocks) and one additive, and a second set of the four
// alpha systems for a back view whose camera looks at them from the other side and sorts them after the scene view. A
// step's particles are read back together with the sorted list one view wrote for it: the first view's (the default)
// for the first set, the back view's for the second. Each list holds exactly the live slots, farthest first by its own
// view's matrix of the step. The back view's lists run the other way by the scene view's depth, so none is the scene
// view's list, and the additive system has none. One more alpha system bursts 700 particles from one point, so every
// key is equal and its list must come back in slot order. The back view lives until the check.
class SortChecks {
public:
  SortChecks(vke::AssetManager& assets,
             vke::RenderingManager& rendering);

  // Advances the systems, requests the readbacks and collects them; once per frame before rendering
  void step(uint32_t frame,
            const vke::View& sceneView);

  void check(uint32_t frame) const;

  void submit(vke::Renderer3D& renderer3D) const;

private:
  struct Probe {
    std::shared_ptr<vke::ParticleSystem> system;
    uint32_t count = 0;
    std::optional<std::vector<vke::ParticleSnapshot>> particles;
    std::optional<std::vector<uint32_t>> sorted;
  };

  vke::RenderingManager& m_rendering;
  std::shared_ptr<vke::View> m_backView;
  std::vector<Probe> m_alpha;
  std::vector<Probe> m_back;
  Probe m_additive;
  Probe m_burst;
  glm::vec4 m_depthRow { 0.0f };
  glm::vec4 m_backDepthRow { 0.0f };
  bool m_backViewRendered = false;

  static void collect(Probe& probe);

  void checkFront() const;

  void checkBack() const;

  void checkBurst() const;
};

#endif
