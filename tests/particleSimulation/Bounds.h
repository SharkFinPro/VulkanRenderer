#ifndef PARTICLESIMULATION_BOUNDS_H
#define PARTICLESIMULATION_BOUNDS_H

#include <source/components/assets/particleSystems/ParticleSystem.h>
#include <source/components/profiler/FrameStatistics.h>
#include <glm/mat4x4.hpp>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <vector>

namespace vke {
  class AssetManager;
  class Renderer3D;
}

// GPU checks of a particle system's world bounds (ParticleBounds.h):
// - a world-space system under gravity, noise and drag whose emitter moves every frame: each readback's live particles
//   lie inside the bounds the system reported for that step;
// - a system behind the camera is not drawn: the frame's draw calls (FrameStatistics) match a frame without it, while
//   the same system in front of the camera adds one, and setDescription changing only its color every frame keeps it
//   culled.
class BoundsChecks {
public:
  explicit BoundsChecks(vke::AssetManager& assets);

  // Moves the emitter, advances the systems and requests readbacks; once per frame before rendering
  void step(uint32_t frame);

  // Submits the moving system and the probe that belongs to the frame
  void submit(vke::Renderer3D& renderer3D,
              uint32_t frame) const;

  // After render(): keeps the bounds of a requested step and the draw calls of the frames the profiler published
  void afterRender(uint32_t frame,
                   const vke::FrameStatistics& statistics);

  void check(uint32_t frame) const;

private:
  using Particles = std::vector<vke::ParticleSnapshot>;

  std::shared_ptr<vke::ParticleSystem> m_moving;
  std::shared_ptr<vke::ParticleSystem> m_visible; // a fixed probe in front of the camera
  std::shared_ptr<vke::ParticleSystem> m_behind;  // a fixed probe behind it
  glm::mat4 m_model { 1.0f };

  std::vector<Particles> m_readbacks;                    // in request order
  std::vector<std::optional<vke::AABB>> m_bounds;        // the bounds after each requested step
  std::map<uint64_t, uint32_t> m_drawCalls;              // by published frame number

  void checkMovingBounds() const;
  void checkCulling() const;

  // The draw calls of the frames in [first, first + count) of the script, or nullopt when one is not published
  [[nodiscard]] std::optional<uint32_t> drawCallsOf(uint32_t first) const;
};

#endif
