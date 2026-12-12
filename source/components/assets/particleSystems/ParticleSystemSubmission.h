#ifndef VKE_PARTICLESYSTEMSUBMISSION_H
#define VKE_PARTICLESYSTEMSUBMISSION_H

#include "components/renderingManager/ViewMask.h"
#include <glm/mat4x4.hpp>
#include <memory>

namespace vke {

  class ParticleSystem;

  // A system the application submits for a frame, with the transform of its emitter.
  struct ParticleSystemSubmission {
    std::shared_ptr<ParticleSystem> system;
    glm::mat4 modelMatrix { 1.0f };
    // The views that draw it
    ViewMask viewMask;
  };

} // vke

#endif //VKE_PARTICLESYSTEMSUBMISSION_H
