#ifndef VKE_PARTICLEEMITTERDESCRIPTION_H
#define VKE_PARTICLEEMITTERDESCRIPTION_H

#include <cstdint>
#include <glm/vec3.hpp>
#include <glm/vec4.hpp>
#include <memory>
#include <string>
#include <vector>

namespace vke {
  class Texture2D;

  inline constexpr uint32_t MAX_PARTICLE_BURSTS = 8;
  inline constexpr uint32_t MAX_PARTICLE_CURVE_KEYS = 8; // per gradient or curve
  // 65535 workgroups of 256, the dispatch size every device supports
  inline constexpr uint32_t MAX_PARTICLE_CAPACITY = 65535u * 256u;

  enum class ParticleEmitterShape { point, sphere, cone, box };
  enum class ParticleBlend { alpha, additive };
  enum class ParticleFacing { camera, velocity, horizontal };
  enum class ParticleSimulationSpace { world, local };

  struct ParticleRange {
    float min = 0.0f;
    float max = 0.0f;
  };

  struct ParticleBurst {
    float time = 0.0f; // seconds into the cycle
    uint32_t count = 0;
  };

  struct ParticleColorKey {
    float time = 0.0f; // normalized age, 0..1
    glm::vec4 color { 1.0f };
  };

  struct ParticleCurveKey {
    float time = 0.0f; // normalized age, 0..1
    float value = 1.0f;
  };

  struct ParticleShapeDescription {
    ParticleEmitterShape type = ParticleEmitterShape::point;
    float radius = 1.0f;          // sphere and cone base
    float coneAngle = 0.4363323f; // half angle in radians (25 degrees)
    glm::vec3 boxSize { 1.0f };   // full extents
    bool surfaceOnly = false;     // emit from the surface rather than the volume
    bool randomDirection = false; // ignore the shape's direction
  };

  struct ParticleFlipbook {
    uint32_t rows = 1;
    uint32_t columns = 1;
    float frameRate = 0.0f; // 0: play once over the particle's life
  };

  // Plain data; the GPU side copies it into fixed arrays, so vectors are fine here.
  struct ParticleEmitterDescription {
    uint32_t maxParticles = 1000;
    float duration = 5.0f;
    bool looping = true;
    bool prewarm = false; // start a looping emitter as if it had run a full cycle; the clock does not use it
    float rate = 10.0f; // particles per second
    std::vector<ParticleBurst> bursts;
    ParticleShapeDescription shape;
    ParticleRange lifetime { 1.0f, 2.0f };
    ParticleRange speed { 1.0f, 2.0f };
    ParticleRange size { 0.1f, 0.2f };
    ParticleRange rotation { 0.0f, 0.0f };        // radians
    ParticleRange angularVelocity { 0.0f, 0.0f }; // radians per second
    std::vector<ParticleColorKey> colorOverLife;  // empty: opaque white
    std::vector<ParticleCurveKey> sizeOverLife;   // multiplier; empty: 1
    std::vector<ParticleCurveKey> speedOverLife;  // multiplier; empty: 1
    float gravityMultiplier = 0.0f;
    float drag = 0.0f;
    glm::vec3 constantForce { 0.0f };
    // An acceleration of noiseStrength * value noise (each axis in [-1, 1]) sampled at position * noiseFrequency in
    // simulation space; the system's seed picks the field. Frequency 0 makes it one constant random force.
    float noiseStrength = 0.0f;
    float noiseFrequency = 1.0f;
    // The system holds the texture, and so does each frame slot that bound it until the slot rebinds, so
    // AssetManager::release retires it only after that.
    std::shared_ptr<Texture2D> texture; // null: a soft round sprite
    ParticleFlipbook flipbook;
    ParticleBlend blend = ParticleBlend::alpha;
    ParticleFacing facing = ParticleFacing::camera;
    float velocityStretch = 0.1f; // velocity facing: seconds of travel the quad's length adds to its size
    ParticleSimulationSpace space = ParticleSimulationSpace::world;
  };

  // Every problem with the description, one readable sentence each naming the field; empty when it is valid.
  [[nodiscard]] std::vector<std::string> findParticleEmitterProblems(const ParticleEmitterDescription& description);

  // Throws std::invalid_argument listing every problem (joined with "; ") when there is any.
  void validateParticleEmitterDescription(const ParticleEmitterDescription& description);
}

#endif
