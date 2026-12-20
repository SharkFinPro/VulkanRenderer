#ifndef VKE_SWORDFERNPIPELINE_H
#define VKE_SWORDFERNPIPELINE_H

#include "FoliagePipeline.h"
#include "components/renderingManager/renderer3D/foliage/Swordfern.h"
#include <span>

namespace vke {

  struct FoliageGeometryRange;

  // Draws sword ferns (Swordfern.vert, one instance per frond strip) and writes their traced triangles (Swordfern.comp)
  class SwordfernPipeline final : public FoliagePipeline {
  public:
    SwordfernPipeline(const std::shared_ptr<LogicalDevice>& logicalDevice,
                      const vk::raii::CommandPool& commandPool,
                      vk::DescriptorPool descriptorPool,
                      const std::shared_ptr<DescriptorSet>& lightingDescriptorSet,
                      vk::DescriptorSetLayout velocityDescriptorSetLayout);

    void render(const RenderInfo* renderInfo,
                std::span<const Swordfern> ferns,
                float time) const;

    // The velocity prepass's draw of the ferns, each posed at time and at previousTime; velocityDescriptorSet is the
    // frame's velocity set (set 2).
    void renderVelocity(const RenderInfo* renderInfo,
                        std::span<const Swordfern> ferns,
                        vk::DescriptorSet velocityDescriptorSet,
                        float time,
                        float previousTime) const;

    // Records the generator for each fern with a range, writing its triangles at the range's first vertex of the buffer
    // at vertices. Ferns and ranges pair up by index; only where ray tracing is supported.
    void generate(const std::shared_ptr<CommandBuffer>& commandBuffer,
                  std::span<const Swordfern> ferns,
                  std::span<const FoliageGeometryRange> ranges,
                  float time,
                  vk::DeviceAddress vertices) const;
  };

} // namespace vke

#endif //VKE_SWORDFERNPIPELINE_H
