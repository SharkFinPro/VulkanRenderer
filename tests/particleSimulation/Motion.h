#ifndef PARTICLESIMULATION_MOTION_H
#define PARTICLESIMULATION_MOTION_H

#include <source/components/assets/particleSystems/ParticleSystem.h>
#include <glm/mat4x4.hpp>
#include <cstdint>
#include <memory>
#include <vector>

namespace vke {
  class AssetManager;
  class Renderer3D;
}

// GPU checks of particle motion against the C++ mirror (ParticleMotion.h), through readbacks:
// - a spawn's catch-up and the frame steps after it, under gravity, a constant force, drag, a speed curve and noise,
//   in world space and in local space;
// - a world-space spawn's speed scales with the model;
// - switching simulation space converts the live particles, there and back, and clears them when the model has no
//   inverse.
class MotionChecks {
public:
  explicit MotionChecks(vke::AssetManager& assets);

  // Advances the systems, switches spaces, requests and collects readbacks; once per frame before rendering
  void step(uint32_t frame);

  void check(uint32_t frame) const;

  void submit(vke::Renderer3D& renderer3D) const;

private:
  using Particles = std::vector<vke::ParticleSnapshot>;

  struct Checked {
    std::shared_ptr<vke::ParticleSystem> system;
    glm::mat4 model;
    std::vector<Particles> readbacks; // in request order
  };

  Checked m_forced;
  Checked m_scaled;
  Checked m_switcher;
  Checked m_forcedLocal;
  Checked m_singular; // its model has no inverse, so a switch to local space clears it

  void requestReadbacks(uint32_t frame) const;

  void checkForced() const;
  void checkScaled() const;
  void checkSwitch() const;
  void checkForcedLocal() const;
  void checkSingular() const;
};

#endif
