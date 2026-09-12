#include "Mesh.h"
#include "../../commandBuffer/CommandBuffer.h"
#include "../../commandBuffer/SingleUseCommandBuffer.h"
#include "../../logicalDevice/LogicalDevice.h"
#include "../../physicalDevice/PhysicalDevice.h"
#include "../../../utilities/Buffers.h"
#include <utility>

namespace vke {

  Mesh::Mesh(const std::shared_ptr<LogicalDevice>& logicalDevice,
             const vk::CommandPool& commandPool,
             std::vector<Vertex> vertices,
             std::vector<uint32_t> indices,
             const uint32_t materialIndex)
    : m_vertices(std::move(vertices)),
      m_indices(std::move(indices)),
      m_materialIndex(materialIndex)
  {
    createVertexBuffer(logicalDevice, commandPool);
    createIndexBuffer(logicalDevice, commandPool);
    createBLAS(logicalDevice, commandPool);
  }

  void Mesh::createVertexBuffer(const std::shared_ptr<LogicalDevice>& logicalDevice,
                                const vk::CommandPool& commandPool)
  {
    const vk::DeviceSize bufferSize = sizeof(m_vertices[0]) * m_vertices.size();

    vk::raii::Buffer stagingBuffer = nullptr;
    vk::raii::DeviceMemory stagingBufferMemory = nullptr;
    Buffers::createBuffer(
      logicalDevice,
      bufferSize,
      vk::BufferUsageFlagBits::eTransferSrc,
      vk::MemoryPropertyFlagBits::eHostVisible | vk::MemoryPropertyFlagBits::eHostCoherent,
      stagingBuffer,
      stagingBufferMemory
    );

    Buffers::doMappedMemoryOperation(stagingBufferMemory, [this, bufferSize](void* data) {
      memcpy(data, m_vertices.data(), bufferSize);
    });

    vk::BufferUsageFlags usage = vk::BufferUsageFlagBits::eTransferDst |
                                 vk::BufferUsageFlagBits::eVertexBuffer;

    if (logicalDevice->getPhysicalDevice()->supportsRayTracing())
    {
      // eTransferSrc because this buffer is the *source* RayTracer copies into
      // its merged vertex buffer for an unskinned object -- the same role
      // SkinnedGeometry's posed buffer plays for a skinned one.
      usage |= vk::BufferUsageFlagBits::eStorageBuffer |
               vk::BufferUsageFlagBits::eShaderDeviceAddress |
               vk::BufferUsageFlagBits::eAccelerationStructureBuildInputReadOnlyKHR |
               vk::BufferUsageFlagBits::eTransferSrc;
    }

    Buffers::createBuffer(
      logicalDevice,
      bufferSize,
      usage,
      vk::MemoryPropertyFlagBits::eDeviceLocal,
      m_vertexBuffer,
      m_vertexBufferMemory
    );

    Buffers::copyBuffer(
      logicalDevice,
      commandPool,
      logicalDevice->getGraphicsQueue(),
      stagingBuffer,
      m_vertexBuffer,
      bufferSize
    );
  }

  void Mesh::createIndexBuffer(const std::shared_ptr<LogicalDevice>& logicalDevice,
                               const vk::CommandPool& commandPool)
  {
    const vk::DeviceSize bufferSize = sizeof(m_indices[0]) * m_indices.size();

    vk::raii::Buffer stagingBuffer = nullptr;
    vk::raii::DeviceMemory stagingBufferMemory = nullptr;

    Buffers::createBuffer(
      logicalDevice,
      bufferSize,
      vk::BufferUsageFlagBits::eTransferSrc,
      vk::MemoryPropertyFlagBits::eHostVisible | vk::MemoryPropertyFlagBits::eHostCoherent,
      stagingBuffer,
      stagingBufferMemory
    );

    Buffers::doMappedMemoryOperation(stagingBufferMemory, [this, bufferSize](void* data) {
      memcpy(data, m_indices.data(), bufferSize);
    });

    Buffers::createBuffer(
      logicalDevice,
      bufferSize,
      vk::BufferUsageFlagBits::eTransferDst | vk::BufferUsageFlagBits::eIndexBuffer |
      (logicalDevice->getPhysicalDevice()->supportsRayTracing() ? vk::BufferUsageFlagBits::eStorageBuffer | vk::BufferUsageFlagBits::eShaderDeviceAddress | vk::BufferUsageFlagBits::eAccelerationStructureBuildInputReadOnlyKHR : vk::BufferUsageFlags{}),
      vk::MemoryPropertyFlagBits::eDeviceLocal,
      m_indexBuffer,
      m_indexBufferMemory
    );

    Buffers::copyBuffer(logicalDevice, commandPool, logicalDevice->getGraphicsQueue(), *stagingBuffer,
                        *m_indexBuffer, bufferSize);
  }

  void Mesh::bind(const std::shared_ptr<CommandBuffer>& commandBuffer,
                  const vk::Buffer vertexBuffer) const
  {
    const std::vector<vk::DeviceSize> offsets = {0};
    commandBuffer->bindVertexBuffers(0, { vertexBuffer ? vertexBuffer : *m_vertexBuffer }, offsets);

    commandBuffer->bindIndexBuffer(*m_indexBuffer, 0, vk::IndexType::eUint32);
  }

  void Mesh::draw(const std::shared_ptr<CommandBuffer>& commandBuffer,
                  const vk::Buffer vertexBuffer) const
  {
    bind(commandBuffer, vertexBuffer);

    commandBuffer->drawIndexed(static_cast<uint32_t>(m_indices.size()), 1, 0, 0, 0);
  }

  void Mesh::createBLAS(const std::shared_ptr<LogicalDevice>& logicalDevice,
                        const vk::CommandPool& commandPool)
  {
    if (!logicalDevice->getPhysicalDevice()->supportsRayTracing())
    {
      return;
    }

    vk::AccelerationStructureGeometryTrianglesDataKHR trianglesData{};
    vk::AccelerationStructureGeometryKHR geometry{};
    vk::AccelerationStructureBuildGeometryInfoKHR buildGeometryInfo{};

    createCoreBLASData(logicalDevice, trianglesData, geometry, buildGeometryInfo);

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

  void Mesh::createCoreBLASData(const std::shared_ptr<LogicalDevice>& logicalDevice,
                                vk::AccelerationStructureGeometryTrianglesDataKHR& trianglesData,
                                vk::AccelerationStructureGeometryKHR& geometry,
                                vk::AccelerationStructureBuildGeometryInfoKHR& buildGeometryInfo) const
  {
    trianglesData = {
      .vertexFormat = vk::Format::eR32G32B32Sfloat,
      .vertexData = logicalDevice->getBufferDeviceAddress(*m_vertexBuffer),
      .vertexStride = sizeof(Vertex),
      .maxVertex = static_cast<uint32_t>(m_vertices.size() - 1),
      .indexType = vk::IndexType::eUint32,
      .indexData = logicalDevice->getBufferDeviceAddress(*m_indexBuffer)
    };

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

  void Mesh::populateBLAS(const std::shared_ptr<LogicalDevice>& logicalDevice,
                          const vk::CommandPool& commandPool,
                          vk::AccelerationStructureBuildGeometryInfoKHR& buildGeometryInfo,
                          const vk::AccelerationStructureBuildSizesInfoKHR& buildSizesInfo,
                          const uint32_t primitiveCount) const
  {
    vk::raii::Buffer scratchBuffer = nullptr;
    vk::raii::DeviceMemory scratchBufferMemory = nullptr;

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

  vk::AccelerationStructureKHR Mesh::getBLAS() const
  {
    return *m_blas;
  }

  vk::Buffer Mesh::getIndexBuffer() const
  {
    return *m_indexBuffer;
  }

  vk::Buffer Mesh::getVertexBuffer() const
  {
    return *m_vertexBuffer;
  }

  const std::vector<Vertex>& Mesh::getVertices() const
  {
    return m_vertices;
  }

  const std::vector<uint32_t>& Mesh::getIndices() const
  {
    return m_indices;
  }

  uint32_t Mesh::getMaterialIndex() const
  {
    return m_materialIndex;
  }

} // namespace vke
