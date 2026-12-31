#ifndef PARTICLESIMULATION_EXCLUSION_H
#define PARTICLESIMULATION_EXCLUSION_H

#include <source/components/assets/particleSystems/ParticleSystem.h>
#include <glm/mat4x4.hpp>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <vector>

namespace vke {
  class AssetManager;
  class Renderer3D;
}

// GPU checks of exclusion volumes through readbacks: snow falling from a wide box over a room leaves no particle in the
// room or under it, while the same seed without volumes puts some there; a sheet thinner than a step's fall, a prewarm,
// a rotated box and a local space system under a turned model; volumes set on a frozen system kill what is inside;
// removing them lets particles back.
class ExclusionChecks {
public:
  explicit ExclusionChecks(vke::AssetManager& assets);

  // Advances the systems, changes volumes, requests and collects readbacks; once per frame before rendering
  void step(uint32_t frame);

  void check(uint32_t frame) const;

  void submit(vke::Renderer3D& renderer3D) const;

private:
  struct Subject {
    std::shared_ptr<vke::ParticleSystem> system;
    glm::mat4 model { 1.0f };
    std::vector<std::vector<vke::ParticleSnapshot>> readbacks;
  };

  Subject m_open;
  Subject m_covered;
  Subject m_tilted;
  Subject m_sheltered;
  Subject m_prewarmedOpen;
  Subject m_prewarmed;
  Subject m_localOpen;
  Subject m_local;
  Subject m_frozen;

  [[nodiscard]] std::vector<Subject*> subjects();
  void stepFrozen(uint32_t frame);
  void checkFalling() const;
  void checkFrozen() const;
};

#endif
