#ifndef VKE_SKINNINGPIPELINE_H
#define VKE_SKINNINGPIPELINE_H

#include "components/pipelines/ComputePipeline.h"
#include <vulkan/vulkan_raii.hpp>
#include <cstddef>
#include <cstdint>
#include <memory>

namespace vke {

  class CommandBuffer;
  class LogicalDevice;

  // What one skinned mesh is posed from and into, as device addresses; the push constants of skinning/Skin.comp
  struct SkinningPush {
    // Vertex each
    vk::DeviceAddress rest = 0;
    // SkinVertex each
    vk::DeviceAddress skin = 0;
    // A glm::mat4 for every joint (resolveSkinMatrices)
    vk::DeviceAddress joints = 0;
    // Vertex each, written, and read before that where they moved
    vk::DeviceAddress posed = 0;
    // SkinShapes::firstDeltas, SkinShapes::deltas and a float for every shape; only read if shaped
    vk::DeviceAddress firstShapeDeltas = 0;
    vk::DeviceAddress shapeDeltas = 0;
    vk::DeviceAddress shapeWeights = 0;
    // The first so many are written
    uint32_t vertexCount = 0;
    // Of how many, from the first on, posed holds the vertices of the frame before, from which each says how far it
    // moved (SkinMotion.glsl)
    uint32_t movedVertices = 0;
    // Whether shape keys move vertices before the joints do
    vk::Bool32 shaped = vk::False;
    // Whether the three below, of a SmoothedSkin (RigSmoothing.h), are there and followed
    vk::Bool32 smoothed = vk::False;
    vk::DeviceAddress smoothedVertices = 0;
    vk::DeviceAddress smoothedPoints = 0;
    vk::DeviceAddress smoothedParts = 0;
  };

  static_assert(offsetof(SkinningPush, firstShapeDeltas) == 32 && offsetof(SkinningPush, vertexCount) == 56 &&
                offsetof(SkinningPush, shaped) == 64 && offsetof(SkinningPush, smoothedVertices) == 72 &&
                sizeof(SkinningPush) == 96);

  // The compute pipeline that writes the vertices of skinned meshes in their poses, for every pass to read
  class SkinningPipeline final : public ComputePipeline {
  public:
    explicit SkinningPipeline(const std::shared_ptr<LogicalDevice>& logicalDevice);

    // Before any number of skin calls
    void bind(const CommandBuffer& commandBuffer) const;

    // One mesh of at most s_maxVertices. The caller records the barriers.
    void skin(const CommandBuffer& commandBuffer,
              const SkinningPush& push) const;

    // local_size_x of the shader
    static constexpr uint32_t s_groupSize = 64;

    // In as many groups as every device dispatches at once
    static constexpr uint32_t s_maxVertices = 65535 * s_groupSize;
  };

} // namespace vke

#endif //VKE_SKINNINGPIPELINE_H
