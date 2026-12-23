#ifndef VKE_FOGPIPELINE_H
#define VKE_FOGPIPELINE_H

#include "components/pipelines/ComputePipeline.h"
#include <vulkan/vulkan_raii.hpp>
#include <memory>
#include <vector>

namespace vke {

  class CommandBuffer;
  class FogTarget;
  class LogicalDevice;

  // What recording one view's fog needs
  struct FogRecordInfo {
    std::shared_ptr<CommandBuffer> commandBuffer;
    FogTarget& target;                // The view's volumes and sets, its uniform block already written for the frame
    vk::DescriptorSet lightingSet;    // The frame's lighting set, with the view's cascades recorded
    uint32_t currentFrame;
  };

  // The volumetric fog's two compute passes: inject the scattering into the froxels, then integrate it along each
  // column from the eye outward. The apply pass is a graphics one (PipelineType::fogApply).
  class FogPipeline final {
  public:
    FogPipeline(const std::shared_ptr<LogicalDevice>& logicalDevice,
                vk::DescriptorSetLayout fogDescriptorSetLayout,
                vk::DescriptorSetLayout lightingDescriptorSetLayout);

    // Outside render passes, after the shadow maps are readable by compute. Leaves the integrated volume in
    // ShaderReadOnlyOptimal for the fragment stage.
    void record(const FogRecordInfo& info) const;

  private:
    class Pass final : public ComputePipeline {
    public:
      Pass(const std::shared_ptr<LogicalDevice>& logicalDevice,
           std::vector<vk::DescriptorSetLayout> layouts,
           const char* shader,
           const char* debugName);

      // Binds the pipeline with the fog set at 0 and, when given, the lighting set at 1
      void bind(const CommandBuffer& commandBuffer,
                vk::DescriptorSet fogSet,
                vk::DescriptorSet lightingSet = nullptr) const;
    };

    Pass m_inject;
    Pass m_integrate;
  };

} // namespace vke

#endif //VKE_FOGPIPELINE_H
