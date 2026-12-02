#ifndef VKE_FOLIAGEGENERATORPIPELINE_H
#define VKE_FOLIAGEGENERATORPIPELINE_H

#include "components/pipelines/ComputePipeline.h"
#include <cassert>
#include <cstdint>
#include <memory>
#include <string>

namespace vke {

  // A compute pipeline that writes one foliage submission's traced triangles into the frame's foliage vertex buffer,
  // one vertex per invocation in groups of 64 (local_size_x in the generator shaders). Its only input is a push
  // constant holding the buffer's address and the submission's parameters.
  class FoliageGeneratorPipeline final : public ComputePipeline {
  public:
    FoliageGeneratorPipeline(const std::shared_ptr<LogicalDevice>& logicalDevice,
                             const std::string& computeShader,
                             uint32_t pushConstantSize);

    template<typename T>
    void generate(const std::shared_ptr<CommandBuffer>& commandBuffer,
                  const T& pushConstant,
                  uint32_t vertexCount) const;

  private:
    static constexpr uint32_t s_groupSize = 64;

    uint32_t m_pushConstantSize;

    void bind(const std::shared_ptr<CommandBuffer>& commandBuffer) const;
  };

  template<typename T>
  void FoliageGeneratorPipeline::generate(const std::shared_ptr<CommandBuffer>& commandBuffer,
                                          const T& pushConstant,
                                          const uint32_t vertexCount) const
  {
    assert(sizeof(T) == m_pushConstantSize);

    bind(commandBuffer);

    pushConstants<T>(commandBuffer, vk::ShaderStageFlagBits::eCompute, 0, pushConstant);

    commandBuffer->dispatch((vertexCount + s_groupSize - 1) / s_groupSize, 1, 1);
  }

} // namespace vke

#endif //VKE_FOLIAGEGENERATORPIPELINE_H
