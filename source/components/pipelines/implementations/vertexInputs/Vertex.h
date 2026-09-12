#ifndef VKE_VERTEX_H
#define VKE_VERTEX_H

#include <glm/vec2.hpp>
#include <glm/vec3.hpp>
#include <glm/vec4.hpp>
#include <vulkan/vulkan_raii.hpp>
#include <array>

namespace vke {

  // Upper bound on the bone palette a skinned pipeline can address. The palette
  // is a storage buffer, so this only bounds the per-object allocation.
  inline constexpr uint32_t MAX_BONES = 128;

  // Mirrored by the GLSL Vertex in shaders/common/VertexData.glsl, which the
  // ray tracing hit shader and the skinning compute passes read the merged
  // vertex storage buffer through. Changing the layout here without changing it
  // there produces shredded geometry, not a validation error -- the
  // static_asserts below exist to make that impossible to miss.
  struct Vertex {
    glm::vec3 pos;
    float padding1;
    glm::vec3 normal;
    float padding2;
    glm::vec2 texCoord;
    // Baked ambient occlusion, carried in the model's COLOR_0 channel. 1 means
    // fully open; models without vertex colours keep that default and so are
    // unaffected. Fits in what was padding, so the vertex does not grow.
    float occlusion = 1.0f;
    // Signed pose response, also from COLOR_0: positive on a muscle belly,
    // negative inside a skin fold. Occupies the last of the old padding, so the
    // vertex still does not grow.
    float flexResponse = 0.0f;
    // Zero weights mean "not skinned"; the skinned vertex shader falls back to
    // the bind-pose position rather than collapsing the vertex to the origin.
    glm::uvec4 boneIds { 0, 0, 0, 0 };
    glm::vec4 boneWeights { 0.0f, 0.0f, 0.0f, 0.0f };
    // xyz is the tangent, w the bitangent handedness. Assimp computes these
    // from the UVs; normal mapping needs them to build the tangent frame.
    glm::vec4 tangent { 1.0f, 0.0f, 0.0f, 1.0f };

    static constexpr vk::VertexInputBindingDescription getBindingDescription()
    {
      return {
        .binding = 0,
        .stride = sizeof(Vertex),
        .inputRate = vk::VertexInputRate::eVertex
      };
    }

    // Attribute locations are fixed by the vertex shaders. Every set below is
    // assembled from these, so a location or a format is written exactly once.
    static constexpr vk::VertexInputAttributeDescription positionAttribute()
    {
      return { .location = 0, .binding = 0, .format = vk::Format::eR32G32B32Sfloat,
               .offset = offsetof(Vertex, pos) };
    }

    static constexpr vk::VertexInputAttributeDescription normalAttribute()
    {
      return { .location = 1, .binding = 0, .format = vk::Format::eR32G32B32Sfloat,
               .offset = offsetof(Vertex, normal) };
    }

    static constexpr vk::VertexInputAttributeDescription texCoordAttribute()
    {
      return { .location = 2, .binding = 0, .format = vk::Format::eR32G32Sfloat,
               .offset = offsetof(Vertex, texCoord) };
    }

    static constexpr vk::VertexInputAttributeDescription boneIdsAttribute()
    {
      return { .location = 3, .binding = 0, .format = vk::Format::eR32G32B32A32Uint,
               .offset = offsetof(Vertex, boneIds) };
    }

    static constexpr vk::VertexInputAttributeDescription boneWeightsAttribute()
    {
      return { .location = 4, .binding = 0, .format = vk::Format::eR32G32B32A32Sfloat,
               .offset = offsetof(Vertex, boneWeights) };
    }

    static constexpr vk::VertexInputAttributeDescription tangentAttribute()
    {
      return { .location = 5, .binding = 0, .format = vk::Format::eR32G32B32A32Sfloat,
               .offset = offsetof(Vertex, tangent) };
    }

    static constexpr vk::VertexInputAttributeDescription occlusionAttribute()
    {
      return { .location = 6, .binding = 0, .format = vk::Format::eR32Sfloat,
               .offset = offsetof(Vertex, occlusion) };
    }

    static constexpr vk::VertexInputAttributeDescription flexResponseAttribute()
    {
      return { .location = 7, .binding = 0, .format = vk::Format::eR32Sfloat,
               .offset = offsetof(Vertex, flexResponse) };
    }

    // A pipeline declares only the attributes its vertex shader reads. The
    // stride is shared, so one declaring fewer ignores the trailing bytes.
    static constexpr std::array<vk::VertexInputAttributeDescription, 3> getAttributeDescriptions()
    {
      return {{ positionAttribute(), normalAttribute(), texCoordAttribute() }};
    }

    static constexpr std::array<vk::VertexInputAttributeDescription, 5> getAttributeDescriptionsSkinned()
    {
      return {{ positionAttribute(), normalAttribute(), texCoordAttribute(),
                boneIdsAttribute(), boneWeightsAttribute() }};
    }

    static constexpr std::array<vk::VertexInputAttributeDescription, 5> getAttributeDescriptionsPbr()
    {
      return {{ positionAttribute(), normalAttribute(), texCoordAttribute(),
                tangentAttribute(), occlusionAttribute() }};
    }

    static constexpr std::array<vk::VertexInputAttributeDescription, 8> getAttributeDescriptionsSkinnedPbr()
    {
      return {{ positionAttribute(), normalAttribute(), texCoordAttribute(),
                boneIdsAttribute(), boneWeightsAttribute(),
                tangentAttribute(), occlusionAttribute(), flexResponseAttribute() }};
    }

    static constexpr std::array<vk::VertexInputAttributeDescription, 1> getAttributeDescriptionsPositionOnly()
    {
      return {{ positionAttribute() }};
    }

    static constexpr std::array<vk::VertexInputAttributeDescription, 2> getAttributeDescriptionsPositionAndNormal()
    {
      return {{ positionAttribute(), normalAttribute() }};
    }
  };

  // Keep in step with the GLSL Vertex in shaders/common/VertexData.glsl. The
  // offsets are what std430 gives that struct; if one of these fires, update
  // the shader to match before changing the numbers here.
  static_assert(sizeof(Vertex) == 96, "Vertex size changed - update VertexData.glsl");
  static_assert(offsetof(Vertex, pos) == 0);
  static_assert(offsetof(Vertex, normal) == 16);
  static_assert(offsetof(Vertex, texCoord) == 32);
  static_assert(offsetof(Vertex, occlusion) == 40);
  static_assert(offsetof(Vertex, flexResponse) == 44);
  static_assert(offsetof(Vertex, boneIds) == 48);
  static_assert(offsetof(Vertex, boneWeights) == 64);
  static_assert(offsetof(Vertex, tangent) == 80);

} // namespace vke

#endif //VKE_VERTEX_H
