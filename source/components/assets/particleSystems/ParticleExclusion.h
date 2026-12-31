#ifndef VKE_PARTICLEEXCLUSION_H
#define VKE_PARTICLEEXCLUSION_H

#include <glm/mat4x4.hpp>
#include <glm/vec3.hpp>

#include <cstdint>
#include <span>
#include <string>
#include <vector>

// Engine-independent: the boxes a particle system's particles do not enter, checked by particleParams
namespace vke {
  inline constexpr uint32_t MAX_PARTICLE_EXCLUSION_VOLUMES = 16;

  // A box of full extents size centered on the origin of transform, which takes it to world space and may rotate and
  // scale it
  struct ParticleExclusionVolume {
    glm::mat4 transform { 1.0f };
    glm::vec3 size { 1.0f };
  };

  // Every problem with the volumes, one readable sentence each; empty when they are valid.
  [[nodiscard]] std::vector<std::string> findParticleExclusionProblems(
    std::span<const ParticleExclusionVolume> volumes);

  // Throws std::invalid_argument listing every problem (joined with "; ") when there is any.
  void validateParticleExclusionVolumes(std::span<const ParticleExclusionVolume> volumes);

  // From world space to the unit box [-0.5, 0.5]^3. In double precision, so that far from the origin the inverse adds no
  // error to that of the particles' own float positions
  [[nodiscard]] glm::dmat4 particleExclusionFromWorld(const ParticleExclusionVolume& volume);

  // Whether the segment from from to to, taken into box space by boxFromParticle, touches the unit box. Mirrors
  // pathEntersBox in Particle.comp.
  [[nodiscard]] bool particlePathEntersExclusion(const glm::mat4& boxFromParticle,
                                                 glm::vec3 from,
                                                 glm::vec3 to);
}

#endif
