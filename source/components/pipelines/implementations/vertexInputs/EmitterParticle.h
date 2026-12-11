#ifndef VKE_EMITTERPARTICLE_H
#define VKE_EMITTERPARTICLE_H

#include <glm/vec4.hpp>
#include <vulkan/vulkan_raii.hpp>
#include <array>

namespace vke {

  // One particle of a ParticleSystem, as the simulation writes it and the draw reads it per instance
  // (shaders/particles/ParticleParams.glsl, struct Particle).
  struct EmitterParticle {
    glm::vec4 positionAge;
    glm::vec4 velocityLifetime;
    glm::vec4 sizeRotationSpin;

    static constexpr vk::VertexInputBindingDescription getBindingDescription()
    {
      return {
        .binding = 0,
        .stride = sizeof(EmitterParticle),
        .inputRate = vk::VertexInputRate::eInstance
      };
    }

    static constexpr std::array<vk::VertexInputAttributeDescription, 3> getAttributeDescriptions()
    {
      return {{
        {
          .location = 0,
          .binding = 0,
          .format = vk::Format::eR32G32B32A32Sfloat,
          .offset = offsetof(EmitterParticle, positionAge)
        },
        {
          .location = 1,
          .binding = 0,
          .format = vk::Format::eR32G32B32A32Sfloat,
          .offset = offsetof(EmitterParticle, velocityLifetime)
        },
        {
          .location = 2,
          .binding = 0,
          .format = vk::Format::eR32G32B32A32Sfloat,
          .offset = offsetof(EmitterParticle, sizeRotationSpin)
        }
      }};
    }
  };

  static_assert(sizeof(EmitterParticle) == 48);

} // namespace vke

#endif //VKE_EMITTERPARTICLE_H
