#ifndef VKE_COMPUTEPIPELINE_H
#define VKE_COMPUTEPIPELINE_H

#include "Pipeline.h"
#include "shaderModules/ShaderModule.h"
#include <cassert>
#include <memory>
#include <string>

namespace vke {

  struct ComputePipelineOptions {
    struct {
      std::string computeShader;

      [[nodiscard]] ShaderModule getShaderModule(const std::shared_ptr<LogicalDevice>& logicalDevice) const
      {
        assert(!computeShader.empty());

        return ShaderModule(logicalDevice, computeShader.c_str(), vk::ShaderStageFlagBits::eCompute);
      }
    } shaders;

    // Values of the shader's specialization constants; only read while the pipeline is created
    const vk::SpecializationInfo* specializationInfo = nullptr;

    std::vector<vk::PushConstantRange> pushConstantRanges;

    std::vector<vk::DescriptorSetLayout> descriptorSetLayouts;
  };

  class ComputePipeline : public Pipeline {
  protected:
    void createPipelineLayout(const std::shared_ptr<LogicalDevice>& logicalDevice,
                              const ComputePipelineOptions& computePipelineOptions);

    void createPipeline(const std::shared_ptr<LogicalDevice>& logicalDevice,
                        const ComputePipelineOptions& computePipelineOptions);
  };

} // namespace vke

#endif //VKE_COMPUTEPIPELINE_H