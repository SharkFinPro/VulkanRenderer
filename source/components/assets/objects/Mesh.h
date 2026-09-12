#ifndef VKE_MESH_H
#define VKE_MESH_H

#include "../../pipelines/implementations/vertexInputs/Vertex.h"
#include <vulkan/vulkan_raii.hpp>
#include <memory>
#include <vector>

namespace vke {

  class CommandBuffer;
  class LogicalDevice;

  // One drawable submesh: a vertex/index buffer pair, its own bottom-level
  // acceleration structure, and a slot into the owning Model's material table.
  class Mesh {
  public:
    Mesh(const std::shared_ptr<LogicalDevice>& logicalDevice,
         const vk::CommandPool& commandPool,
         std::vector<Vertex> vertices,
         std::vector<uint32_t> indices,
         uint32_t materialIndex);

    // A null `vertexBuffer` draws this mesh's own; a skinned object passes its
    // posed buffer instead.
    void draw(const std::shared_ptr<CommandBuffer>& commandBuffer,
              vk::Buffer vertexBuffer = nullptr) const;

    void bind(const std::shared_ptr<CommandBuffer>& commandBuffer,
              vk::Buffer vertexBuffer = nullptr) const;

    [[nodiscard]] vk::AccelerationStructureKHR getBLAS() const;

    // Indices do not move with a pose, so SkinnedGeometry builds its posed
    // acceleration structures against this buffer rather than copying it.
    [[nodiscard]] vk::Buffer getIndexBuffer() const;

    // Bind pose. What the ray tracer copies into its merged buffer for an
    // unskinned object; a skinned one supplies its posed buffer instead.
    [[nodiscard]] vk::Buffer getVertexBuffer() const;

    [[nodiscard]] const std::vector<Vertex>& getVertices() const;

    [[nodiscard]] const std::vector<uint32_t>& getIndices() const;

    [[nodiscard]] uint32_t getMaterialIndex() const;

  private:
    std::vector<Vertex> m_vertices;
    std::vector<uint32_t> m_indices;

    uint32_t m_materialIndex = 0;

    vk::raii::Buffer m_vertexBuffer = nullptr;
    vk::raii::DeviceMemory m_vertexBufferMemory = nullptr;

    vk::raii::Buffer m_indexBuffer = nullptr;
    vk::raii::DeviceMemory m_indexBufferMemory = nullptr;

    vk::raii::Buffer m_blasBuffer = nullptr;
    vk::raii::DeviceMemory m_blasBufferMemory = nullptr;
    vk::raii::AccelerationStructureKHR m_blas = nullptr;

    void createVertexBuffer(const std::shared_ptr<LogicalDevice>& logicalDevice,
                            const vk::CommandPool& commandPool);

    void createIndexBuffer(const std::shared_ptr<LogicalDevice>& logicalDevice,
                           const vk::CommandPool& commandPool);

    void createBLAS(const std::shared_ptr<LogicalDevice>& logicalDevice,
                    const vk::CommandPool& commandPool);

    void createCoreBLASData(const std::shared_ptr<LogicalDevice>& logicalDevice,
                            vk::AccelerationStructureGeometryTrianglesDataKHR& trianglesData,
                            vk::AccelerationStructureGeometryKHR& geometry,
                            vk::AccelerationStructureBuildGeometryInfoKHR& buildGeometryInfo) const;

    void populateBLAS(const std::shared_ptr<LogicalDevice>& logicalDevice,
                      const vk::CommandPool& commandPool,
                      vk::AccelerationStructureBuildGeometryInfoKHR& buildGeometryInfo,
                      const vk::AccelerationStructureBuildSizesInfoKHR& buildSizesInfo,
                      uint32_t primitiveCount) const;
  };

} // namespace vke

#endif //VKE_MESH_H
