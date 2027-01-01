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
    // Vertex each, written
    vk::DeviceAddress posed = 0;
    uint32_t vertexCount = 0;
  };

  static_assert(offsetof(SkinningPush, vertexCount) == 32 && sizeof(SkinningPush) == 40);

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
