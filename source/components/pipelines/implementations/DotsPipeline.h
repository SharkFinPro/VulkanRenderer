#ifndef VKE_DOTSPIPELINE_H
#define VKE_DOTSPIPELINE_H

#include "components/logicalDevice/PooledMemory.h"
#include "components/pipelines/ComputePipeline.h"
#include "components/pipelines/GraphicsPipeline.h"
#include "components/pipelines/uniformBuffers/UniformBuffer.h"
#include <vulkan/vulkan_raii.hpp>
#include <chrono>
#include <memory>
#include <vector>

namespace vke {

  class DescriptorSet;
  class UniformBuffer;

  constexpr int PARTICLE_COUNT = 8192;

  class DotsPipeline final : public ComputePipeline, public GraphicsPipeline {
  public:
    DotsPipeline(const std::shared_ptr<LogicalDevice>& logicalDevice,
                 const vk::raii::CommandPool& commandPool,
                 vk::DescriptorPool descriptorPool);

    // Makes the draw pipeline again for the scene's sample count, retiring the old one
    void recreateScenePipelines(const std::shared_ptr<LogicalDevice>& logicalDevice);

    void compute(const std::shared_ptr<CommandBuffer>& commandBuffer,
                 uint32_t currentFrame) const;

    // Writes the frame's time step; once per frame, however many views draw the dots.
    void update(uint32_t currentFrame);

    void render(const RenderInfo* renderInfo) const;

  private:
    std::vector<PooledMemory> m_shaderStorageBuffersMemory;
    std::vector<vk::raii::Buffer> m_shaderStorageBuffers;
    std::vector<vk::DescriptorBufferInfo> m_shaderStorageBufferInfos;

    std::shared_ptr<DescriptorSet> m_dotsDescriptorSet;

    std::unique_ptr<UniformBuffer> m_deltaTimeUniform;

    float m_dotSpeed = 1000.0f;
    std::chrono::time_point<std::chrono::steady_clock> m_previousTime;

    void createUniforms(const std::shared_ptr<LogicalDevice>& logicalDevice);

    void createShaderStorageBuffers(const std::shared_ptr<LogicalDevice>& logicalDevice,
                                    const vk::raii::CommandPool& commandPool);

    void createDescriptorSets(const std::shared_ptr<LogicalDevice>& logicalDevice,
                              vk::DescriptorPool descriptorPool);
  };

} // namespace vke

#endif //VKE_DOTSPIPELINE_H
