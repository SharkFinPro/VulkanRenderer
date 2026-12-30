#ifndef VKE_SMOKEPIPELINE_H
#define VKE_SMOKEPIPELINE_H

#include "components/pipelines/ComputePipeline.h"
#include "components/pipelines/GraphicsPipeline.h"
#include <vulkan/vulkan_raii.hpp>
#include <memory>
#include <vector>

namespace vke {

  class DescriptorSet;
  class SmokeSystem;

  class SmokePipeline final : public ComputePipeline, public GraphicsPipeline {
  public:
    SmokePipeline(const std::shared_ptr<LogicalDevice>& logicalDevice,
                  const std::shared_ptr<DescriptorSet>& lightingDescriptorSet,
                  vk::DescriptorSetLayout smokeSystemDescriptorSetLayout,
                  vk::DescriptorSetLayout fogDescriptorSetLayout);

    // Makes the draw pipelines again for the scene's sample count, retiring the old ones
    void recreateScenePipelines(const std::shared_ptr<LogicalDevice>& logicalDevice);

    void compute(const std::shared_ptr<CommandBuffer>& commandBuffer,
                 uint32_t currentFrame,
                 const std::vector<std::shared_ptr<SmokeSystem>>* systems) const;

    void render(const RenderInfo* renderInfo,
                const std::vector<std::shared_ptr<SmokeSystem>>* systems) const;

  private:
    std::shared_ptr<DescriptorSet> m_lightingDescriptorSet;

    vk::DescriptorSetLayout m_smokeSystemDescriptorSetLayout;
    vk::DescriptorSetLayout m_fogDescriptorSetLayout;

    [[nodiscard]] GraphicsPipelineOptions createDrawOptions(const std::shared_ptr<LogicalDevice>& logicalDevice,
                                                            bool fogged) const;

    // For a view with fog, its fog set at set 2
    std::unique_ptr<GraphicsPipeline> m_foggedPipeline;
  };

} // namespace vke

#endif //VKE_SMOKEPIPELINE_H
