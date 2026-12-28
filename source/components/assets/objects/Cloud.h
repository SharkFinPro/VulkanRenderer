#ifndef VULKANPROJECT_CLOUD_H
#define VULKANPROJECT_CLOUD_H

#include "components/logicalDevice/PooledMemory.h"
#include "components/logicalDevice/DeviceObject.h"
#include <glm/vec3.hpp>
#include <vulkan/vulkan_raii.hpp>
#include <cstddef>
#include <cstdint>
#include <memory>

namespace vke {

  class LogicalDevice;

  struct CloudUniform {
    float frequency = 20.0f;
    float amplitude = 3.0f;
    float density = 0.15f;
    float yScale = 0.15f;
    float time = 0.0f;
    // The three below are filled by the ray tracer for the shadow march; 0 when no cloud is traced
    uint32_t enabled = 0;
    alignas(16) glm::vec3 translation { 0.0f };
    alignas(16) glm::vec3 scale { 1.0f };
  };

  // The std140 offsets of the CloudUniform block (rayTracing/CloudDensity.glsl)
  static_assert(offsetof(CloudUniform, time) == 16);
  static_assert(offsetof(CloudUniform, enabled) == 20);
  static_assert(offsetof(CloudUniform, translation) == 32);
  static_assert(offsetof(CloudUniform, scale) == 48);
  static_assert(sizeof(CloudUniform) == 64);

  class Cloud final : public DeviceObject {
  public:
    Cloud(std::shared_ptr<LogicalDevice> logicalDevice,
          const vk::CommandPool& commandPool);

    ~Cloud() override;

    [[nodiscard]] vk::AccelerationStructureKHR getBLAS() const;

    [[nodiscard]] CloudUniform getUniformData() const;

    [[nodiscard]] float getFrequency() const;
    [[nodiscard]] float getAmplitude() const;
    [[nodiscard]] float getDensity() const;
    [[nodiscard]] float getYScale() const;
    [[nodiscard]] float getTime() const;
    [[nodiscard]] glm::vec3 getTranslation() const;
    [[nodiscard]] glm::vec3 getScale() const;

    void setFrequency(float frequency);
    void setAmplitude(float amplitude);
    void setDensity(float density);
    void setYScale(float yScale);
    void setTime(float time);
    void setTranslation(glm::vec3 translation);
    void setScale(glm::vec3 scale);

  protected:
    void destroyVulkanObjects() override;

  private:
    PooledMemory m_blasBufferMemory;
    vk::raii::Buffer m_blasBuffer = nullptr;
    vk::raii::AccelerationStructureKHR m_blas = nullptr;

    vk::AabbPositionsKHR m_aabbPositions {
      -1.0f, -1.0f, -1.0f,
      1.0f, 1.0f, 1.0f
    };

    PooledMemory m_aabbBufferMemory;
    vk::raii::Buffer m_aabbBuffer = nullptr;

    CloudUniform m_uniformData;

    glm::vec3 m_translation = glm::vec3(0.0f, 500.0f, 0.0f);
    glm::vec3 m_scale = glm::vec3(5500.0f, 400.0f, 5500.0f);

    void createAABBBuffer(const vk::CommandPool& commandPool);

    void createBLAS(const vk::CommandPool& commandPool);

    void createCoreBLASData(vk::AccelerationStructureGeometryAabbsDataKHR& aabbsData,
                            vk::AccelerationStructureGeometryKHR& geometry,
                            vk::AccelerationStructureBuildGeometryInfoKHR& buildGeometryInfo) const;

    void populateBLAS(const vk::CommandPool& commandPool,
                      vk::AccelerationStructureBuildGeometryInfoKHR& buildGeometryInfo,
                      const vk::AccelerationStructureBuildSizesInfoKHR& buildSizesInfo) const;
  };
} // vke

#endif //VULKANPROJECT_CLOUD_H