#ifndef VKE_PIPELINE_H
#define VKE_PIPELINE_H

#include "components/commandBuffer/CommandBuffer.h"
#include <vulkan/vulkan_raii.hpp>
#include <memory>
#include <string_view>

namespace vke {

  class LogicalDevice;

  class Pipeline {
  public:
    virtual ~Pipeline() = default;

    // Names the pipeline, and its layout with " layout" added, in validation messages and captures.
    void setDebugName(const LogicalDevice& logicalDevice,
                      std::string_view name) const;

    // Hands the pipeline and its layout to the deferred destruction queue, leaving this without them
    void retire(LogicalDevice& logicalDevice);

    template<typename T>
    void pushConstants(const std::shared_ptr<CommandBuffer>& commandBuffer,
                       vk::ShaderStageFlags stageFlags,
                       uint32_t offset,
                       const T& data) const;

  protected:
    vk::raii::PipelineLayout m_pipelineLayout = nullptr;

    vk::raii::Pipeline m_pipeline = nullptr;
  };

  template<typename T>
  void Pipeline::pushConstants(const std::shared_ptr<CommandBuffer>& commandBuffer,
                               const vk::ShaderStageFlags stageFlags,
                               const uint32_t offset,
                               const T& data) const
  {
    commandBuffer->pushConstants<T>(m_pipelineLayout, stageFlags, offset, data);
  }

} // namespace vke

#endif //VKE_PIPELINE_H