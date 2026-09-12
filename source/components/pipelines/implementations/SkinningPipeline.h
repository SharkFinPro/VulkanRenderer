#ifndef VKE_SKINNINGPIPELINE_H
#define VKE_SKINNINGPIPELINE_H

#include "../ComputePipeline.h"
#include <vulkan/vulkan_raii.hpp>
#include <memory>

namespace vke {

  class CommandBuffer;

  // Poses a skinned submesh into the buffer both render paths read, which is
  // what makes them agree structurally rather than by maintenance.
  //
  // `shaders/compute/SkinVertices.comp` includes the same `common/Skinning.glsl`
  // the raster vertex shaders do, so the maths has exactly one definition.
  class SkinningPipeline final : public ComputePipeline {
  public:
    // Matches the push block in SkinVertices.comp.
    struct Push {
      uint32_t vertexCount;
    };

    SkinningPipeline(const std::shared_ptr<LogicalDevice>& logicalDevice,
                     vk::DescriptorSetLayout submeshLayout);

    void bind(const CommandBuffer& commandBuffer) const;

    // `descriptorSet` names one submesh's bind vertices, posed vertices and
    // bone palette.
    void dispatch(const CommandBuffer& commandBuffer,
                  vk::DescriptorSet descriptorSet,
                  uint32_t vertexCount) const;

    // Must match local_size_x in the shader.
    static constexpr uint32_t GROUP_SIZE = 256;

    // The bindings SkinVertices.comp declares, so the owner and the shader
    // cannot disagree about them.
    [[nodiscard]] static std::vector<vk::DescriptorSetLayoutBinding> layoutBindings();
  };

} // namespace vke

#endif //VKE_SKINNINGPIPELINE_H
