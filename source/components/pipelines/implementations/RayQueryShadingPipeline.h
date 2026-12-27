#ifndef VKE_RAYQUERYSHADINGPIPELINE_H
#define VKE_RAYQUERYSHADINGPIPELINE_H

#include "components/pipelines/ComputePipeline.h"
#include "components/renderingManager/renderer3D/RayQueryShading.h"
#include <vulkan/vulkan_raii.hpp>
#include <memory>

namespace vke {

  class CommandBuffer;
  struct DeferredLightingPush;
  class LogicalDevice;

  // The sets of shaders/rayTracing/RayQueryShading.glsl, in set order
  struct RayQueryShadingSets {
    vk::DescriptorSet rayTracing;
    vk::DescriptorSet lighting;
    vk::DescriptorSet output;
    // Null for the variant that finds its first surfaces itself
    vk::DescriptorSet gbuffer;
  };

  // The compute pass that shades a ray traced view with ray queries, in one of its two variants: first surfaces from the
  // G-buffer, or (without a G-buffer layout) from ray queries. It shades only the features it is created with.
  class RayQueryShadingPipeline final : public ComputePipeline {
  public:
    RayQueryShadingPipeline(const std::shared_ptr<LogicalDevice>& logicalDevice,
                            vk::DescriptorSetLayout rayTracingLayout,
                            vk::DescriptorSetLayout lightingLayout,
                            vk::DescriptorSetLayout outputLayout,
                            RayQueryFeatures features,
                            vk::DescriptorSetLayout gbufferLayout = nullptr);

    // Shades the extent into the output set's images, which are in the general layout, outside render passes. push is
    // null for the variant without a G-buffer.
    void record(const CommandBuffer& commandBuffer,
                const RayQueryShadingSets& sets,
                const DeferredLightingPush* push,
                vk::Extent2D extent) const;
  };

} // namespace vke

#endif //VKE_RAYQUERYSHADINGPIPELINE_H
