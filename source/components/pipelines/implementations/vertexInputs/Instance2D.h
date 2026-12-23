#ifndef VKE_INSTANCE2D_H
#define VKE_INSTANCE2D_H

#include <vulkan/vulkan_raii.hpp>
#include <glm/vec2.hpp>
#include <glm/vec4.hpp>
#include <array>
#include <cstddef>

namespace vke {

  // One 2D shape of any kind; shaders/2D/Instance2D.glsl reads it
  struct Instance2D {
    // The columns of the 2D affine transform's linear part: xy the first, zw the second
    glm::vec4 axes;
    glm::vec2 translation;
    // Rectangle and glyph: x, y, width, height. Ellipse: center, width, height. Triangle: the first two corners.
    glm::vec4 bounds;
    // Glyph: u0, v0, u1, v1. Triangle: the third corner in xy.
    glm::vec4 uv;
    glm::vec4 color;

    static constexpr vk::VertexInputBindingDescription getBindingDescription()
    {
      return {
        .binding = 0,
        .stride = sizeof(Instance2D),
        .inputRate = vk::VertexInputRate::eInstance
      };
    }

    static constexpr std::array<vk::VertexInputAttributeDescription, 5> getAttributeDescriptions()
    {
      return {{
        {
          .location = 0,
          .binding = 0,
          .format = vk::Format::eR32G32B32A32Sfloat,
          .offset = offsetof(Instance2D, axes)
        },
        {
          .location = 1,
          .binding = 0,
          .format = vk::Format::eR32G32Sfloat,
          .offset = offsetof(Instance2D, translation)
        },
        {
          .location = 2,
          .binding = 0,
          .format = vk::Format::eR32G32B32A32Sfloat,
          .offset = offsetof(Instance2D, bounds)
        },
        {
          .location = 3,
          .binding = 0,
          .format = vk::Format::eR32G32B32A32Sfloat,
          .offset = offsetof(Instance2D, uv)
        },
        {
          .location = 4,
          .binding = 0,
          .format = vk::Format::eR32G32B32A32Sfloat,
          .offset = offsetof(Instance2D, color)
        }
      }};
    }
  };

  static_assert(sizeof(Instance2D) == 72, "The vertex attributes assume a tightly packed Instance2D");

} // namespace vke

#endif //VKE_INSTANCE2D_H
