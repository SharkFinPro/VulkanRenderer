#ifndef VKE_PUSHCONSTANTSTAGES_H
#define VKE_PUSHCONSTANTSTAGES_H

#include "components/pipelines/implementations/common/PipelineTypes.h"
#include <vulkan/vulkan_raii.hpp>

namespace vke {

  // The stages of each object pipeline's push constant range, read by both the pipelines' layouts and the pushes, which
  // must agree; none for a pipeline without parameters
  [[nodiscard]] constexpr vk::ShaderStageFlags pushConstantStages(const PipelineType pipelineType)
  {
    constexpr auto vertex = vk::ShaderStageFlagBits::eVertex;
    constexpr auto geometry = vk::ShaderStageFlagBits::eGeometry;
    constexpr auto fragment = vk::ShaderStageFlagBits::eFragment;

    switch (pipelineType)
    {
      case PipelineType::cubeMap:
      case PipelineType::ellipticalDots:
      case PipelineType::magnifyWhirlMosaic:
      case PipelineType::noisyEllipticalDots:
        return fragment;
      case PipelineType::bumpyCurtain:
      case PipelineType::curtain:
        return vertex | fragment;
      case PipelineType::crosses:
        return geometry | fragment;
      case PipelineType::snake:
        return vertex | geometry | fragment;
      default:
        return {};
    }
  }

} // namespace vke

#endif //VKE_PUSHCONSTANTSTAGES_H
