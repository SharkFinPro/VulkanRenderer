#ifndef VKE_BLOOMPASS_H
#define VKE_BLOOMPASS_H

#include "PostProcess.h"
#include <vulkan/vulkan.hpp>
#include <memory>

namespace vke {

  class BloomTarget;
  class CommandBuffer;
  class PipelineManager;

  struct BloomPassInfo {
    const std::shared_ptr<CommandBuffer>& commandBuffer;
    const std::shared_ptr<PipelineManager>& pipelineManager;
    const BloomTarget& target;
    // The HDR image the bloom reads, sampled (RenderTarget::getPostSourceDescriptorSet)
    vk::DescriptorSet sourceSet;
    // The view's exposure set, bound in manual mode too since the prefilter shader declares it
    vk::DescriptorSet exposureSet;
    const PostProcessSettings& settings;
    // The view's extent, which the viewport and scissor are restored to
    vk::Extent2D viewExtent;
  };

  // Records the bloom of one view, outside render passes, after the exposure pass (the prefilter applies this frame's
  // exposure): a prefilter of the source image into level 0 (13 taps with a Karis average, then the soft threshold), a
  // 13 tap downsample into each level below, then a 3 x 3 tent upsample of each level added onto the one above it, and
  // the barriers around each level. It leaves level 0 readable by the fragment shader of the tonemap pass, and the
  // viewport and scissor at the view's extent.
  void recordBloom(const BloomPassInfo& info);

} // namespace vke

#endif //VKE_BLOOMPASS_H
