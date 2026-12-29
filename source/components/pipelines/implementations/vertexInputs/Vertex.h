#ifndef VKE_VERTEX_H
#define VKE_VERTEX_H

#include <glm/vec2.hpp>
#include <glm/vec3.hpp>
#include <vulkan/vulkan_raii.hpp>
#include <array>
#include <cstddef>

namespace vke {

  struct Vertex {
    glm::vec3 pos;
    float padding1;
    glm::vec3 normal;
    float padding2;
    glm::vec2 texCoord;
    glm::vec2 padding3;

    static constexpr vk::VertexInputBindingDescription getBindingDescription()
    {
      return {
        .binding = 0,
        .stride = sizeof(Vertex),
        .inputRate = vk::VertexInputRate::eVertex
      };
    }

    static constexpr std::array<vk::VertexInputAttributeDescription, 3> getAttributeDescriptions()
    {
      return {{
        {
          .location = 0,
          .binding = 0,
          .format = vk::Format::eR32G32B32Sfloat,
          .offset = offsetof(Vertex, pos)
        },
        {
          .location = 1,
          .binding = 0,
          .format = vk::Format::eR32G32B32Sfloat,
          .offset = offsetof(Vertex, normal)
        },
        {
          .location = 2,
          .binding = 0,
          .format = vk::Format::eR32G32Sfloat,
          .offset = offsetof(Vertex, texCoord)
        }
      }};
    }

    static constexpr std::array<vk::VertexInputAttributeDescription, 1> getAttributeDescriptionsPositionOnly()
    {
      return {{
        {
          .location = 0,
          .binding = 0,
          .format = vk::Format::eR32G32B32Sfloat,
          .offset = offsetof(Vertex, pos)
        }
      }};
    }

    static constexpr std::array<vk::VertexInputAttributeDescription, 2> getAttributeDescriptionsPositionAndNormal()
    {
      return {{
        {
          .location = 0,
          .binding = 0,
          .format = vk::Format::eR32G32B32Sfloat,
          .offset = offsetof(Vertex, pos)
        },
        {
          .location = 1,
          .binding = 0,
          .format = vk::Format::eR32G32B32Sfloat,
          .offset = offsetof(Vertex, normal)
        }
      }};
    }

    // Locations 0 and 2, as the full layout has them
    static constexpr std::array<vk::VertexInputAttributeDescription, 2> getAttributeDescriptionsPositionAndTexCoord()
    {
      const auto full = getAttributeDescriptions();

      return {{ full[0], full[2] }};
    }
  };

  static_assert(sizeof(Vertex) == 48 && offsetof(Vertex, pos) == 0 && offsetof(Vertex, normal) == 16 &&
                offsetof(Vertex, texCoord) == 32,
                "Vertex must match the std430 layout in rayTracing/HitGeometry.glsl");

} // namespace vke

#endif //VKE_VERTEX_H
