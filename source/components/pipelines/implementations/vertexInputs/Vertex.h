#ifndef VKE_VERTEX_H
#define VKE_VERTEX_H

#include <glm/vec2.hpp>
#include <glm/vec3.hpp>
#include <vulkan/vulkan_raii.hpp>
#include <array>
#include <cstddef>
#include <cstdint>

namespace vke {

  // The vertices of a posed skinned mesh have how far they moved since the frame before in padding1, padding2 and
  // padding3.x; in any other they hold nothing of use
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

    // Locations 3 to 5 of the passes that write velocity (skinning/SkinMotion.glsl)
    static constexpr std::array<vk::VertexInputAttributeDescription, 3> getMotionAttributes()
    {
      constexpr auto at = [](const uint32_t location, const size_t offset) {
        return vk::VertexInputAttributeDescription {
          .location = location,
          .binding = 0,
          .format = vk::Format::eR32Sfloat,
          .offset = static_cast<uint32_t>(offset)
        };
      };

      return {{
        at(3, offsetof(Vertex, padding1)),
        at(4, offsetof(Vertex, padding2)),
        at(5, offsetof(Vertex, padding3))
      }};
    }

    // The full layout with the motion
    static constexpr std::array<vk::VertexInputAttributeDescription, 6> getAttributeDescriptionsAndMotion()
    {
      const auto full = getAttributeDescriptions();
      const auto motion = getMotionAttributes();

      return {{ full[0], full[1], full[2], motion[0], motion[1], motion[2] }};
    }

    static constexpr std::array<vk::VertexInputAttributeDescription, 5> getAttributeDescriptionsPositionTexCoordAndMotion()
    {
      const auto full = getAttributeDescriptions();
      const auto motion = getMotionAttributes();

      return {{ full[0], full[2], motion[0], motion[1], motion[2] }};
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
