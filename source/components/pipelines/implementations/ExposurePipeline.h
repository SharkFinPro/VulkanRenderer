#ifndef VKE_EXPOSUREPIPELINE_H
#define VKE_EXPOSUREPIPELINE_H

#include "components/pipelines/ComputePipeline.h"
#include <vulkan/vulkan_raii.hpp>
#include <memory>

namespace vke {

  class CommandBuffer;
  class LogicalDevice;
  struct ExposureAveragePush;

  // Measures a view's scene color for automatic exposure: a histogram of its luminance, then an average that adapts the
  // stored exposure toward it and writes the scale the tonemap pass applies. Both read the view's exposure set
  // (RenderTargetLayouts::getExposureDescriptorSetLayout) as set 0.
  class ExposurePipeline final {
  public:
    ExposurePipeline(const std::shared_ptr<LogicalDevice>& logicalDevice,
                     vk::DescriptorSetLayout exposureDescriptorSetLayout);

    // Records the histogram of the scene image, then the average, with the barriers between them and around them: the
    // earlier frames' average and tonemap passes before, the tonemap pass after. Outside render passes, after the scene
    // image is readable by compute. buffersZeroed is true on the frame whose commands just zeroed the buffers
    // (RenderTarget::zeroExposureBuffers), which the histogram pass then waits for too.
    void record(const std::shared_ptr<CommandBuffer>& commandBuffer,
                vk::DescriptorSet exposureDescriptorSet,
                vk::Extent2D extent,
                const ExposureAveragePush& push,
                bool buffersZeroed) const;

  private:
    class Pass final : public ComputePipeline {
    public:
      Pass(const std::shared_ptr<LogicalDevice>& logicalDevice,
           vk::DescriptorSetLayout layout,
           const char* shader,
           uint32_t pushSize,
           const char* debugName);

      void bind(const CommandBuffer& commandBuffer,
                vk::DescriptorSet descriptorSet) const;

      template<typename T>
      void push(const CommandBuffer& commandBuffer,
                const T& data) const
      {
        commandBuffer.pushConstants<T>(m_pipelineLayout, vk::ShaderStageFlagBits::eCompute, 0, data);
      }
    };

    Pass m_histogram;
    Pass m_average;
  };

} // namespace vke

#endif //VKE_EXPOSUREPIPELINE_H
