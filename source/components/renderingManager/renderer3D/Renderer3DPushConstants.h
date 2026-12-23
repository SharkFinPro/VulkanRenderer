#ifndef VULKANPROJECT_RENDERER3DPUSHCONSTANTS_H
#define VULKANPROJECT_RENDERER3DPUSHCONSTANTS_H

#include "PipelineParameters.h"
#include <glm/mat4x4.hpp>
#include <glm/vec3.hpp>
#include <glm/vec4.hpp>
#include <algorithm>
#include <cstddef>
#include <cstdint>

namespace vke {

  // Blocks of floats alone are the parameters themselves
  using BumpyCurtainPushConstant = BumpyCurtainParameters;
  using CurtainPushConstant = CurtainParameters;
  using EllipticalDotsPushConstant = EllipticalDotsParameters;
  using MagnifyWhirlMosaicPushConstant = MagnifyWhirlMosaicParameters;
  using NoisyEllipticalDotsPushConstant = NoisyEllipticalDotsParameters;
  using SnakePushConstant = SnakeParameters;

  struct CrossesPushConstant {
    // No shader reads it
    glm::vec3 position;
    float quantize;
    float size;
    float shininess;
    float blueDepth;
    float redDepth;
    int level;
    // A uint in the shader, so that no padding follows a bool
    uint32_t useChromaDepth;
  };

  struct CubeMapPushConstant {
    // The camera position of the view being drawn
    glm::vec3 position;
    CubeMapParameters parameters;
  };

  struct GridPushConstant {
    glm::mat4 viewProj;
    glm::vec3 viewPosition;
  };

  static_assert(sizeof(BumpyCurtainPushConstant) == 20);
  static_assert(sizeof(CurtainPushConstant) == 12);
  static_assert(sizeof(EllipticalDotsPushConstant) == 16);
  static_assert(sizeof(MagnifyWhirlMosaicPushConstant) == 24);
  static_assert(sizeof(NoisyEllipticalDotsPushConstant) == 24);
  static_assert(sizeof(SnakePushConstant) == 4);
  static_assert(offsetof(CrossesPushConstant, quantize) == 12);
  static_assert(offsetof(CrossesPushConstant, level) == 32);
  static_assert(offsetof(CrossesPushConstant, useChromaDepth) == 36);
  static_assert(sizeof(CrossesPushConstant) == 40);
  static_assert(offsetof(CubeMapPushConstant, parameters) == 12);
  static_assert(sizeof(CubeMapPushConstant) == 32);

  // The block a pipeline's parameters are pushed as. viewPosition is the camera position of the view being drawn.
  template <typename Parameters>
  [[nodiscard]] Parameters makePushConstant(const Parameters& parameters,
                                            const glm::vec3& /*viewPosition*/)
  {
    return parameters;
  }

  [[nodiscard]] inline CrossesPushConstant makePushConstant(const CrossesParameters& parameters,
                                                            const glm::vec3& /*viewPosition*/)
  {
    return {
      .position = glm::vec3(0.0f),
      .quantize = parameters.quantize,
      .size = parameters.size,
      .shininess = parameters.shininess,
      .blueDepth = parameters.blueDepth,
      .redDepth = parameters.redDepth,
      .level = std::clamp(parameters.level, 0, CrossesParameters::s_maxLevel),
      .useChromaDepth = parameters.useChromaDepth
    };
  }

  [[nodiscard]] inline CubeMapPushConstant makePushConstant(const CubeMapParameters& parameters,
                                                            const glm::vec3& viewPosition)
  {
    return {
      .position = viewPosition,
      .parameters = parameters
    };
  }

} // namespace vke

#endif //VULKANPROJECT_RENDERER3DPUSHCONSTANTS_H
