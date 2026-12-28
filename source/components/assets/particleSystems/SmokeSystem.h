#ifndef VULKANPROJECT_SMOKESYSTEM_H
#define VULKANPROJECT_SMOKESYSTEM_H

#include "components/logicalDevice/PooledMemory.h"
#include "components/logicalDevice/DeviceObject.h"
#include <glm/vec3.hpp>
#include <vulkan/vulkan_raii.hpp>
#include <chrono>
#include <memory>
#include <vector>

namespace vke {

  class DescriptorAllocator;
  class DescriptorSet;
  class LogicalDevice;
  struct RenderInfo;
  struct SmokeParticle;
  class UniformBuffer;

  class SmokeSystem final : public DeviceObject {
  public:
    SmokeSystem(const std::shared_ptr<LogicalDevice>& logicalDevice,
                vk::CommandPool commandPool,
                const std::shared_ptr<DescriptorAllocator>& descriptorAllocator,
                vk::DescriptorSetLayout smokeSystemDescriptorSetLayout,
                glm::vec3 position,
                uint32_t numParticles);

    ~SmokeSystem() override;

    // Once per frame, before the frame's compute is recorded: advances the simulation's time and writes the smoke uniform.
    void update(uint32_t currentFrame);

    // Records the view's transform into the frame's buffer; once per view, with the barriers
    // Renderer3D::recordViewUniforms issues around it.
    void recordViewUniforms(const RenderInfo& renderInfo) const;

    [[nodiscard]] uint32_t getNumParticles() const;

    [[nodiscard]] std::shared_ptr<DescriptorSet> getSmokeSystemDescriptorSet() const;

    [[nodiscard]] vk::Buffer getSmokeSystemShaderStorageBuffer(uint32_t currentFrame) const;

    [[nodiscard]] glm::vec3 getPosition() const;

    [[nodiscard]] float getSpeed() const;

    [[nodiscard]] float getSpreadFactor() const;

    [[nodiscard]] float getMaxSpreadDistance() const;

    [[nodiscard]] float getWindStrength() const;

    void setPosition(const glm::vec3& position);

    void setSpeed(float speed);

    void setSpreadFactor(float spreadFactor);

    void setMaxSpreadDistance(float maxSpreadDistance);

    void setWindStrength(float windStrength);

  protected:
    // The descriptor set and the uniform buffers are shut down on their own.
    void destroyVulkanObjects() override;

  private:
    std::vector<PooledMemory> m_shaderStorageBuffersMemory;
    std::vector<vk::raii::Buffer> m_shaderStorageBuffers;
    std::vector<vk::DescriptorBufferInfo> m_shaderStorageBufferInfos;

    std::shared_ptr<DescriptorSet> m_smokeSystemDescriptorSet;

    std::shared_ptr<UniformBuffer> m_deltaTimeUniform;
    std::shared_ptr<UniformBuffer> m_transformUniform;
    std::shared_ptr<UniformBuffer> m_smokeUniform;

    float m_dotSpeed = 0.75f;
    std::chrono::time_point<std::chrono::steady_clock> m_previousTime;

    uint32_t m_numParticles = 0;

    bool m_ran = false;

    struct SmokeUniform {
      glm::vec3 systemPosition;
      float spreadFactor;
      float maxSpreadDistance;
      float windStrength;
    };

    SmokeUniform m_smokeUBO {
      .spreadFactor = 0.3f,
      .maxSpreadDistance = 7.0f,
      .windStrength = 0.4f
    };

    void createUniforms(const std::shared_ptr<LogicalDevice>& logicalDevice);

    void createShaderStorageBuffers(const std::shared_ptr<LogicalDevice>& logicalDevice,
                                    const vk::CommandPool& commandPool);

    void uploadShaderStorageBuffers(const std::shared_ptr<LogicalDevice>& logicalDevice,
                                    const vk::CommandPool& commandPool,
                                    const std::vector<SmokeParticle>& particles);

    void createDescriptorSet(const std::shared_ptr<LogicalDevice>& logicalDevice,
                             const std::shared_ptr<DescriptorAllocator>& descriptorAllocator,
                             vk::DescriptorSetLayout smokeSystemDescriptorSetLayout);
  };
} // vke

#endif //VULKANPROJECT_SMOKESYSTEM_H