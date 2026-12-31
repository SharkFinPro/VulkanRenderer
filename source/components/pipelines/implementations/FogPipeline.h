#ifndef VKE_FOGPIPELINE_H
#define VKE_FOGPIPELINE_H

#include "components/pipelines/ComputePipeline.h"
#include <vulkan/vulkan_raii.hpp>
#include <array>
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
    // The frame's ray tracing set when a TLAS was built: shadows come from ray queries. Null: from the shadow maps
    vk::DescriptorSet rayTracingSet {};
    bool alphaCutouts = false;        // Whether a traced object may be cut out
  };

  // The volumetric fog's two compute passes: inject the scattering into the froxels, then integrate it along each
  // column from the eye outward. The apply pass is a graphics one (PipelineType::fogApply). The inject pass of a ray
  // traced view (post/FogInjectTraced.comp) is created by the first prepareTraced that asks for it.
  class FogPipeline final {
  public:
    // rayTracingDescriptorSetLayout is null on a device without ray tracing
    FogPipeline(const std::shared_ptr<LogicalDevice>& logicalDevice,
                vk::DescriptorSetLayout fogDescriptorSetLayout,
                vk::DescriptorSetLayout lightingDescriptorSetLayout,
                vk::DescriptorSetLayout rayTracingDescriptorSetLayout);

    // Creates the traced inject pass if there is none yet; before the views that record it, which several threads may
    void prepareTraced(bool alphaCutouts);

    // Outside render passes, after the shadow maps are readable by compute, or the TLAS when info names the ray tracing
    // set, whose pass prepareTraced has made. Leaves the integrated volume in ShaderReadOnlyOptimal for the fragment
    // stage.
    void record(const FogRecordInfo& info) const;

  private:
    class Pass final : public ComputePipeline {
    public:
      Pass(const std::shared_ptr<LogicalDevice>& logicalDevice,
           std::vector<vk::DescriptorSetLayout> layouts,
           const char* shader,
           const char* debugName,
           const vk::SpecializationInfo* specializationInfo = nullptr);

      // Binds the pipeline and its sets, from set 0 on
      void bind(const CommandBuffer& commandBuffer,
                const vk::ArrayProxy<const vk::DescriptorSet>& sets) const;
    };

    std::shared_ptr<LogicalDevice> m_logicalDevice;
    vk::DescriptorSetLayout m_fogLayout;
    vk::DescriptorSetLayout m_lightingLayout;
    vk::DescriptorSetLayout m_rayTracingLayout;

    Pass m_inject;
    Pass m_integrate;
    // Indexed by alphaCutouts
    std::array<std::unique_ptr<Pass>, 2> m_tracedInject;
  };

} // namespace vke

#endif //VKE_FOGPIPELINE_H
