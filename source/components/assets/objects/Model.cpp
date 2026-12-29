#include "Model.h"
#include "ModelImport.h"
#include "components/commandBuffer/CommandBuffer.h"
#include "components/commandBuffer/SingleUseCommandBuffer.h"
#include "components/logicalDevice/LogicalDevice.h"
#include "components/physicalDevice/PhysicalDevice.h"
#include "utilities/Buffers.h"
#include <cstring>
#include <stdexcept>
#include <utility>

namespace vke {

  Model::Model(const std::shared_ptr<LogicalDevice>& logicalDevice,
               const vk::CommandPool& commandPool,
               const char* path,
               const glm::vec3 rotation)
    : DeviceObject(logicalDevice, ResourceKind::model)
  {
    loadModel(path, glm::quat(glm::radians(rotation)));

    computeBounds();

    createBuffers(logicalDevice, commandPool);
  }

  Model::Model(const std::shared_ptr<LogicalDevice>& logicalDevice,
               const vk::CommandPool& commandPool,
               const char* path,
               const glm::quat orientation)
    : DeviceObject(logicalDevice, ResourceKind::model)
  {
    loadModel(path, glm::normalize(orientation));

    computeBounds();

    createBuffers(logicalDevice, commandPool);
  }

  Model::Model(const std::shared_ptr<LogicalDevice>& logicalDevice,
               const vk::CommandPool& commandPool,
               const std::span<const Vertex> vertices,
               const std::span<const uint32_t> indices)
    : DeviceObject(logicalDevice, ResourceKind::model)
  {
    if (vertices.empty())
    {
      throw std::invalid_argument("Model: no vertices");
    }

    if (indices.empty())
    {
      throw std::invalid_argument("Model: no indices");
    }

    if (indices.size() % 3 != 0)
    {
      throw std::invalid_argument("Model: index count is not a multiple of three");
    }

    for (const uint32_t index : indices)
    {
      if (index >= vertices.size())
      {
        throw std::invalid_argument("Model: index out of range");
      }
    }

    m_vertices.assign(vertices.begin(), vertices.end());
    m_indices.assign(indices.begin(), indices.end());

    computeBounds();

    createBuffers(logicalDevice, commandPool);
  }

  void Model::destroyVulkanObjects()
  {
    // Acceleration structure, then its buffer, then each buffer before its memory
    m_blas.clear();
    m_blasBuffer.clear();
    m_blasBufferMemory.clear();
    m_indexBuffer.clear();
    m_indexBufferMemory.clear();
    m_vertexBuffer.clear();
    m_vertexBufferMemory.clear();
  }

  void Model::loadModel(const char* path,
                        const glm::quat orientation)
  {
    ImportedModel imported = importModel(path, orientation);
    m_vertices = std::move(imported.vertices);
    m_indices = std::move(imported.indices);
    m_doubleSided = imported.doubleSided;
    m_alphaCutoff = imported.alphaCutoff;
  }

  void Model::computeBounds()
  {
    m_bounds = AABB {};

    for (const Vertex& vertex : m_vertices)
    {
      m_bounds.expand(vertex.pos);
    }
  }

  void Model::createBuffers(const std::shared_ptr<LogicalDevice>& logicalDevice,
                            const vk::CommandPool& commandPool)
  {
    createDeviceLocalBuffer(
      logicalDevice,
      commandPool,
      m_vertices.data(),
      sizeof(m_vertices[0]) * m_vertices.size(),
      vk::BufferUsageFlagBits::eVertexBuffer,
      m_vertexBuffer,
      m_vertexBufferMemory
    );

    createDeviceLocalBuffer(
      logicalDevice,
      commandPool,
      m_indices.data(),
      sizeof(m_indices[0]) * m_indices.size(),
      vk::BufferUsageFlagBits::eIndexBuffer,
      m_indexBuffer,
      m_indexBufferMemory
    );

    createBLAS(logicalDevice, commandPool);
  }

  void Model::createDeviceLocalBuffer(const std::shared_ptr<LogicalDevice>& logicalDevice,
                                      const vk::CommandPool& commandPool,
                                      const void* data,
                                      const vk::DeviceSize bufferSize,
                                      const vk::BufferUsageFlagBits usage,
                                      vk::raii::Buffer& buffer,
                                      PooledMemory& bufferMemory)
  {
    PooledMemory stagingBufferMemory;
    vk::raii::Buffer stagingBuffer = nullptr;
    Buffers::createBuffer(
      logicalDevice,
      bufferSize,
      vk::BufferUsageFlagBits::eTransferSrc,
      vk::MemoryPropertyFlagBits::eHostVisible | vk::MemoryPropertyFlagBits::eHostCoherent,
      stagingBuffer,
      stagingBufferMemory
    );

    Buffers::doMappedMemoryOperation(stagingBufferMemory, [data, bufferSize](void* mapped) {
      std::memcpy(mapped, data, bufferSize);
    });

    Buffers::createBuffer(
      logicalDevice,
      bufferSize,
      vk::BufferUsageFlagBits::eTransferDst | usage |
      (logicalDevice->getPhysicalDevice()->supportsRayTracing() ? vk::BufferUsageFlagBits::eStorageBuffer | vk::BufferUsageFlagBits::eShaderDeviceAddress | vk::BufferUsageFlagBits::eAccelerationStructureBuildInputReadOnlyKHR : vk::BufferUsageFlags{}),
      vk::MemoryPropertyFlagBits::eDeviceLocal,
      buffer,
      bufferMemory
    );

    Buffers::copyBuffer(
      logicalDevice,
      commandPool,
      logicalDevice->getGraphicsQueue(),
      stagingBuffer,
      buffer,
      bufferSize
    );
  }

  void Model::bind(const std::shared_ptr<CommandBuffer>& commandBuffer) const
  {
    constexpr vk::DeviceSize offsets = 0;
    commandBuffer->bindVertexBuffers(0, { m_vertexBuffer }, offsets);

    commandBuffer->bindIndexBuffer(*m_indexBuffer, 0, vk::IndexType::eUint32);
  }

  void Model::createBLAS(const std::shared_ptr<LogicalDevice>& logicalDevice,
                         const vk::CommandPool& commandPool)
  {
    if (!logicalDevice->getPhysicalDevice()->supportsRayTracing())
    {
      return;
    }

    vk::AccelerationStructureGeometryTrianglesDataKHR trianglesData{};
    vk::AccelerationStructureGeometryKHR geometry{};
    vk::AccelerationStructureBuildGeometryInfoKHR buildGeometryInfo{};

    createCoreBLASData(trianglesData, geometry, buildGeometryInfo);

    const auto primitiveCount = static_cast<uint32_t>(m_indices.size() / 3);

    vk::AccelerationStructureBuildSizesInfoKHR buildSizesInfo{};

    logicalDevice->getAccelerationStructureBuildSizes(buildGeometryInfo, primitiveCount, buildSizesInfo);

    Buffers::createBuffer(
      logicalDevice,
      buildSizesInfo.accelerationStructureSize,
      vk::BufferUsageFlagBits::eAccelerationStructureStorageKHR | vk::BufferUsageFlagBits::eShaderDeviceAddress,
      vk::MemoryPropertyFlagBits::eDeviceLocal,
      m_blasBuffer,
      m_blasBufferMemory
    );

    const vk::AccelerationStructureCreateInfoKHR accelerationStructureCreateInfo {
      .buffer = *m_blasBuffer,
      .size = buildSizesInfo.accelerationStructureSize,
      .type = vk::AccelerationStructureTypeKHR::eBottomLevel
    };

    m_blas = logicalDevice->createAccelerationStructure(accelerationStructureCreateInfo);

    populateBLAS(logicalDevice, commandPool, buildGeometryInfo, buildSizesInfo, primitiveCount);
  }

  vk::AccelerationStructureGeometryTrianglesDataKHR Model::getTriangles() const
  {
    return {
      .vertexFormat = vk::Format::eR32G32B32Sfloat,
      .vertexData = m_logicalDevice->getBufferDeviceAddress(*m_vertexBuffer),
      .vertexStride = sizeof(Vertex),
      .maxVertex = static_cast<uint32_t>(m_vertices.size() - 1),
      .indexType = vk::IndexType::eUint32,
      .indexData = m_logicalDevice->getBufferDeviceAddress(*m_indexBuffer)
    };
  }

  void Model::createCoreBLASData(vk::AccelerationStructureGeometryTrianglesDataKHR& trianglesData,
                                 vk::AccelerationStructureGeometryKHR& geometry,
                                 vk::AccelerationStructureBuildGeometryInfoKHR& buildGeometryInfo) const
  {
    trianglesData = getTriangles();

    geometry = {
      .geometryType = vk::GeometryTypeKHR::eTriangles,
      .geometry = trianglesData,
      .flags = vk::GeometryFlagBitsKHR::eOpaque
    };

    buildGeometryInfo = {
      .type = vk::AccelerationStructureTypeKHR::eBottomLevel,
      .flags = vk::BuildAccelerationStructureFlagBitsKHR::ePreferFastTrace,
      .geometryCount = 1,
      .pGeometries = &geometry
    };
  }

  void Model::populateBLAS(const std::shared_ptr<LogicalDevice>& logicalDevice,
                           const vk::CommandPool& commandPool,
                           vk::AccelerationStructureBuildGeometryInfoKHR& buildGeometryInfo,
                           const vk::AccelerationStructureBuildSizesInfoKHR& buildSizesInfo,
                           const uint32_t primitiveCount) const
  {
    PooledMemory scratchBufferMemory;
    vk::raii::Buffer scratchBuffer = nullptr;

    Buffers::createBuffer(
      logicalDevice,
      buildSizesInfo.buildScratchSize,
      vk::BufferUsageFlagBits::eStorageBuffer | vk::BufferUsageFlagBits::eShaderDeviceAddress,
      vk::MemoryPropertyFlagBits::eDeviceLocal,
      scratchBuffer,
      scratchBufferMemory
    );

    buildGeometryInfo.dstAccelerationStructure = *m_blas;
    buildGeometryInfo.scratchData.deviceAddress = logicalDevice->getBufferDeviceAddress(*scratchBuffer);

    const vk::AccelerationStructureBuildRangeInfoKHR buildRangeInfo {
      .primitiveCount = primitiveCount,
      .primitiveOffset = 0,
      .firstVertex = 0,
      .transformOffset = 0
    };

    const auto commandBuffer = SingleUseCommandBuffer(logicalDevice, commandPool, logicalDevice->getGraphicsQueue());

    commandBuffer.record([&commandBuffer, buildGeometryInfo, buildRangeInfo] {
      commandBuffer.buildAccelerationStructure(buildGeometryInfo, &buildRangeInfo);
    });
  }

  void Model::draw(const std::shared_ptr<CommandBuffer>& commandBuffer,
                   const uint32_t firstInstance,
                   const uint32_t instanceCount) const
  {
    bind(commandBuffer);

    commandBuffer->drawIndexed(static_cast<uint32_t>(m_indices.size()), instanceCount, 0, 0, firstInstance);
  }

  vk::AccelerationStructureKHR Model::getBLAS() const
  {
    return *m_blas;
  }

  const std::vector<Vertex>& Model::getVertices() const
  {
    return m_vertices;
  }

  const std::vector<uint32_t>& Model::getIndices() const
  {
    return m_indices;
  }

  bool Model::isDoubleSided() const
  {
    return m_doubleSided;
  }

  float Model::getAlphaCutoff() const
  {
    return m_alphaCutoff;
  }

  const AABB& Model::getBounds() const
  {
    return m_bounds;
  }
} // namespace vke