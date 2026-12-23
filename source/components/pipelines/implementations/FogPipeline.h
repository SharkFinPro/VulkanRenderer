#ifndef VKE_FOGPIPELINE_H
#define VKE_FOGPIPELINE_H

#include "components/pipelines/ComputePipeline.h"
#include <vulkan/vulkan_raii.hpp>
#include <memory>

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
    vk::Image sceneImage;             // In ShaderReadOnlyOptimal, readable by compute
    vk::Extent2D extent;
  };

  // The volumetric fog's three compute passes: inject the scattering into the froxels, integrate it along each column
  // from the eye outward, and apply the result to the scene image in place.
  class FogPipeline final {
  public:
    FogPipeline(const std::shared_ptr<LogicalDevice>& logicalDevice,
                vk::DescriptorSetLayout fogDescriptorSetLayout,
                vk::DescriptorSetLayout lightingDescriptorSetLayout);

    // Outside render passes, after the prepass depth, the shadow maps and the scene image are readable by compute. Leaves
    // the scene image in ShaderReadOnlyOptimal for the fragment and compute stages.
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
    Pass m_apply;
  };

} // namespace vke

#endif //VKE_FOGPIPELINE_H
