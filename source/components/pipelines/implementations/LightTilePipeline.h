#ifndef VKE_LIGHTTILEPIPELINE_H
#define VKE_LIGHTTILEPIPELINE_H

#include "components/pipelines/ComputePipeline.h"
#include <vulkan/vulkan_raii.hpp>
#include <cstdint>
#include <memory>

namespace vke {

  class CommandBuffer;
  class LogicalDevice;
  struct LightTileFrame;

  // The compute pass of the light tiles (lighting/lights/LightTiles.h): copies each view's lists into the frame's buffer
  // and writes its tile masks
  class LightTilePipeline final : public ComputePipeline {
  public:
    LightTilePipeline(const std::shared_ptr<LogicalDevice>& logicalDevice,
                      vk::DescriptorSetLayout lightTileDescriptorSetLayout);

    // Outside render passes, once per frame for every view's data, which the later fragment and compute shaders of the
    // command buffer can then read
    void record(const CommandBuffer& commandBuffer,
                const LightTileFrame& frame) const;
  };

} // namespace vke

#endif //VKE_LIGHTTILEPIPELINE_H
