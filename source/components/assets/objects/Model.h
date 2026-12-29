#ifndef VKE_MODEL_H
#define VKE_MODEL_H

#include "components/logicalDevice/PooledMemory.h"
#include "utilities/Bounds.h"
#include "components/logicalDevice/DeviceObject.h"
#include "components/pipelines/implementations/vertexInputs/Vertex.h"
#include <glm/gtc/quaternion.hpp>
#include <glm/vec3.hpp>
#include <vulkan/vulkan_raii.hpp>
#include <memory>
#include <span>
#include <vector>

namespace vke {

  class CommandBuffer;
  class LogicalDevice;

  class Model : public DeviceObject {
  public:
    Model(const std::shared_ptr<LogicalDevice>& logicalDevice,
          const vk::CommandPool& commandPool,
          const char* path,
          glm::vec3 rotation);

    Model(const std::shared_ptr<LogicalDevice>& logicalDevice,
          const vk::CommandPool& commandPool,
          const char* path,
          glm::quat orientation);

    Model(const std::shared_ptr<LogicalDevice>& logicalDevice,
          const vk::CommandPool& commandPool,
          std::span<const Vertex> vertices,
          std::span<const uint32_t> indices);

    // Binds the buffers and draws instanceCount instances. firstInstance reaches the vertex shader as gl_InstanceIndex,
    // which the object pipelines use as the index into the frame's draw slots.
    void draw(const std::shared_ptr<CommandBuffer>& commandBuffer,
              uint32_t firstInstance = 0,
              uint32_t instanceCount = 1) const;

    [[nodiscard]] vk::AccelerationStructureKHR getBLAS() const;

    // The model's buffers as acceleration structure triangles, for a build that places a copy of them itself. Only on a
    // device that ray traces.
    [[nodiscard]] vk::AccelerationStructureGeometryTrianglesDataKHR getTriangles() const;

    [[nodiscard]] const std::vector<Vertex>& getVertices() const;

    [[nodiscard]] const std::vector<uint32_t>& getIndices() const;

    // Whether the model file marks a material double-sided (glTF's doubleSided). The meshes are drawn as one, so one
    // such material says it for the whole model. Nothing turns it on by itself: pass it to RenderObject::setTwoSided.
    [[nodiscard]] bool isDoubleSided() const;

    // The cutoff of a material the model file marks alpha masked (glTF's alphaMode MASK and alphaCutoff), else 0; the
    // largest one where several do. Nothing applies it by itself: pass it to RenderObject::setAlphaCutoff.
    [[nodiscard]] float getAlphaCutoff() const;

    // Local-space bounds of the vertex positions.
    [[nodiscard]] const AABB& getBounds() const;

  protected:
    void destroyVulkanObjects() override;

  private:
    std::vector<Vertex> m_vertices;
    std::vector<uint32_t> m_indices;
    AABB m_bounds;
    bool m_doubleSided = false;
    float m_alphaCutoff = 0.0f;

    PooledMemory m_vertexBufferMemory;
    vk::raii::Buffer m_vertexBuffer = nullptr;

    PooledMemory m_indexBufferMemory;
    vk::raii::Buffer m_indexBuffer = nullptr;

    PooledMemory m_blasBufferMemory;
    vk::raii::Buffer m_blasBuffer = nullptr;
    vk::raii::AccelerationStructureKHR m_blas = nullptr;

    void loadModel(const char* path,
                   glm::quat orientation);

    void computeBounds();

    void createBuffers(const std::shared_ptr<LogicalDevice>& logicalDevice,
                       const vk::CommandPool& commandPool);

    static void createDeviceLocalBuffer(const std::shared_ptr<LogicalDevice>& logicalDevice,
                                        const vk::CommandPool& commandPool,
                                        const void* data,
                                        vk::DeviceSize bufferSize,
                                        vk::BufferUsageFlagBits usage,
                                        vk::raii::Buffer& buffer,
                                        PooledMemory& bufferMemory);

    void bind(const std::shared_ptr<CommandBuffer>& commandBuffer) const;

    void createBLAS(const std::shared_ptr<LogicalDevice>& logicalDevice,
                    const vk::CommandPool& commandPool);

    void createCoreBLASData(vk::AccelerationStructureGeometryTrianglesDataKHR& trianglesData,
                            vk::AccelerationStructureGeometryKHR& geometry,
                            vk::AccelerationStructureBuildGeometryInfoKHR& buildGeometryInfo) const;

    void populateBLAS(const std::shared_ptr<LogicalDevice>& logicalDevice,
                      const vk::CommandPool& commandPool,
                      vk::AccelerationStructureBuildGeometryInfoKHR& buildGeometryInfo,
                      const vk::AccelerationStructureBuildSizesInfoKHR& buildSizesInfo,
                      uint32_t primitiveCount) const;
  };

} // namespace vke

#endif //VKE_MODEL_H
