#ifndef VKE_MODEL_H
#define VKE_MODEL_H

#include "components/logicalDevice/MemoryRecovery.h"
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

    // Device addresses of the vertex and index buffers, for shaders that read them directly; 0 when ray tracing is
    // unsupported.
    [[nodiscard]] vk::DeviceAddress getVertexBufferAddress() const;

    [[nodiscard]] vk::DeviceAddress getIndexBufferAddress() const;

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

    vk::DeviceAddress m_vertexAddress = 0;
    vk::DeviceAddress m_indexAddress = 0;

    // Members are destroyed in reverse order: the acceleration structure, then its buffer, then the memory
    struct Blas {
      PooledMemory memory;
      vk::raii::Buffer buffer = nullptr;
      vk::raii::AccelerationStructureKHR handle = nullptr;
    };

    Blas m_blas;

    void loadModel(const char* path,
                   glm::quat orientation);

    void computeBounds();

    // Uploads the geometry and, on a device that ray traces, builds the BLAS, in one submission that is waited for; a
    // second one compacts a BLAS worth compacting.
    void createBuffers(const std::shared_ptr<LogicalDevice>& logicalDevice,
                       const vk::CommandPool& commandPool);

    void createDeviceBuffers(const std::shared_ptr<LogicalDevice>& logicalDevice,
                             bool rayTracing);

    // Returns the size the BLAS can be compacted to, or 0 without one
    [[nodiscard]] vk::DeviceSize upload(const std::shared_ptr<LogicalDevice>& logicalDevice,
                                        const vk::CommandPool& commandPool,
                                        bool rayTracing);

    // Records the copies out of a buffer holding the vertices, then the indices
    void recordUpload(const CommandBuffer& commandBuffer,
                      vk::Buffer stagingBuffer,
                      bool rayTracing) const;

    void bind(const std::shared_ptr<CommandBuffer>& commandBuffer) const;

    // Returns the size the BLAS can be compacted to
    [[nodiscard]] vk::DeviceSize uploadAndBuildBLAS(const std::shared_ptr<LogicalDevice>& logicalDevice,
                                                    const vk::CommandPool& commandPool,
                                                    vk::Buffer stagingBuffer);

    // Replaces the BLAS with a copy of the given size, unless that saves too little or there is no memory for it
    void compactBLAS(const std::shared_ptr<LogicalDevice>& logicalDevice,
                     const vk::CommandPool& commandPool,
                     vk::DeviceSize size);

    [[nodiscard]] static Blas createBLAS(const std::shared_ptr<LogicalDevice>& logicalDevice,
                                         vk::DeviceSize size,
                                         MemoryRecovery recovery);
  };

} // namespace vke

#endif //VKE_MODEL_H
