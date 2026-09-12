#ifndef VKE_SMOOTHNORMALSPIPELINE_H
#define VKE_SMOOTHNORMALSPIPELINE_H

#include "../ComputePipeline.h"
#include <vulkan/vulkan_raii.hpp>
#include <memory>
#include <vector>

namespace vke {

  class CommandBuffer;

  // Rebuilds posed normals and tangents from the posed surface, in place.
  //
  // A separate pass from skinning, and it has to be: a vertex's smooth normal
  // depends on its *neighbours'* posed positions, so every position must exist
  // before any normal can. Shader: `shaders/compute/SmoothNormals.comp`.
  class SmoothNormalsPipeline final : public ComputePipeline {
  public:
    struct Push {
      uint32_t vertexCount;
    };

    SmoothNormalsPipeline(const std::shared_ptr<LogicalDevice>& logicalDevice,
                          vk::DescriptorSetLayout submeshLayout);

    void bind(const CommandBuffer& commandBuffer) const;

    void dispatch(const CommandBuffer& commandBuffer,
                  vk::DescriptorSet descriptorSet,
                  uint32_t vertexCount) const;

    static constexpr uint32_t GROUP_SIZE = 256;

    [[nodiscard]] static std::vector<vk::DescriptorSetLayoutBinding> layoutBindings();
  };

} // namespace vke

#endif //VKE_SMOOTHNORMALSPIPELINE_H
