#ifndef PARTICLESIMULATION_FINISH_H
#define PARTICLESIMULATION_FINISH_H

#include <source/components/assets/particleSystems/ParticleSystem.h>
#include <cstdint>
#include <memory>
#include <optional>

namespace vke {
  class AssetManager;
  class Renderer3D;
}

// GPU check that a one-shot system submitted every frame reports isFinished: not before its duration has passed, and
// no later than its duration and particle lifetime plus the frames in flight and a little slack.
class FinishChecks {
public:
  explicit FinishChecks(vke::AssetManager& assets);

  // Advances the system and notes the first frame it reports finished; once per frame before rendering
  void step(uint32_t frame);

  void check(uint32_t frame) const;

  void submit(vke::Renderer3D& renderer3D) const;

private:
  std::shared_ptr<vke::ParticleSystem> m_system;
  std::optional<uint32_t> m_firstFinished;
};

#endif
