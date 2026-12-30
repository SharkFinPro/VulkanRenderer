#ifndef VKE_MODEL_H
#define VKE_MODEL_H

#include "ModelLod.h"
#include "components/logicalDevice/MemoryRecovery.h"
#include "components/logicalDevice/PooledMemory.h"
#include "utilities/Bounds.h"
#include "components/logicalDevice/DeviceObject.h"
#include "components/pipelines/implementations/vertexInputs/Vertex.h"
#include <glm/gtc/quaternion.hpp>
#include <glm/vec3.hpp>
#include <vulkan/vulkan_raii.hpp>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <vector>

namespace vke {

  class CommandBuffer;
  class LogicalDevice;
  class UploadQueue;
  struct UploadState;

  // The CPU side of a model. It never changes, so jobs read it without a copy, and they keep it alive.
  struct ModelGeometry {
    std::vector<Vertex> vertices;
    std::vector<uint32_t> indices;
  };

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

    ~Model() override;

    // Binds the buffers and draws instanceCount instances of a level of detail (0 is the model itself, getLodCount()
    // the coarsest). firstInstance reaches the vertex shader as gl_InstanceIndex,
    // which the object pipelines use as the index into the frame's draw slots.
    void draw(const std::shared_ptr<CommandBuffer>& commandBuffer,
              uint32_t firstInstance = 0,
              uint32_t instanceCount = 1,
              uint32_t level = 0) const;

    // The geometry shared with the jobs that read it
    [[nodiscard]] const std::shared_ptr<const ModelGeometry>& getGeometry() const;

    // How many levels coarser than the model itself can be drawn; 0 until they were made and uploaded
    // (AssetManager::updateLevels), and for good when the model is small or there was no memory for them.
    [[nodiscard]] uint32_t getLodCount() const;

    // The squared error of each of those levels in the model's units, level 1 first (LodSelection.h)
    [[nodiscard]] std::span<const float> getLodErrorsSquared() const;

    // The error of a level in the model's units; 0 for level 0
    [[nodiscard]] float getLodError(uint32_t level) const;

    // Uploads count of the levels' indices from first on through the queue. For ModelLodBuilder, once per model from the
    // first index to the last, in as many calls as it likes; the model draws from the levels once the last ones arrived.
    // Returns false without memory for them, and the model is then drawn whole for good.
    [[nodiscard]] bool uploadLods(const ModelLods& lods,
                                  size_t first,
                                  size_t count,
                                  UploadQueue& uploadQueue);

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

    // How far at least the texture coordinates move over one unit of the surface, squared; 0 when they may not move at all
    // (UvDensity.h)
    [[nodiscard]] float getUvDensitySquared() const;

  protected:
    void destroyVulkanObjects() override;

  private:
    std::shared_ptr<const ModelGeometry> m_geometry;
    AABB m_bounds;
    float m_uvDensitySquared = 0.0f;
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

    // The coarser levels: their indices in one buffer, into the model's vertices
    struct LodBuffer {
      PooledMemory memory;
      vk::raii::Buffer buffer = nullptr;
    };

    LodBuffer m_lodBuffer;

    std::vector<ModelLod> m_lods;
    std::vector<float> m_lodErrorsSquared;

    // Set while the queue may write into m_lodBuffer or has; ready once all of the levels can be drawn
    std::shared_ptr<UploadState> m_lodUpload;

    void loadModel(const char* path,
                   glm::quat orientation);

    // Its bounds and its texture density
    void measureGeometry();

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

    void createLodBuffer(const ModelLods& lods);

    void enqueueLodIndices(const ModelLods& lods,
                           size_t first,
                           size_t count,
                           UploadQueue& uploadQueue) const;

    // Drops the levels and what the queue still has of them. The frame being recorded and those in flight may copy into
    // the buffer.
    void dropLods();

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
