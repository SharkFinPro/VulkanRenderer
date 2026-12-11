#ifndef VKE_PARTICLESYSTEMSUBMISSION_H
#define VKE_PARTICLESYSTEMSUBMISSION_H

#include <glm/mat4x4.hpp>
#include <memory>

namespace vke {

  class ParticleSystem;

  // A system the application submits for a frame, with the transform of its emitter.
  struct ParticleSystemSubmission {
    std::shared_ptr<ParticleSystem> system;
    glm::mat4 modelMatrix { 1.0f };
  };

} // vke

#endif //VKE_PARTICLESYSTEMSUBMISSION_H
