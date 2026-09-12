#ifndef VKE_SKINNEDGEOMETRY_H
#define VKE_SKINNEDGEOMETRY_H

// Included rather than forward declared: DualQuaternion and Vertex are both
// passed by value or stored by value below, so the complete types are needed.
#include "Skeleton.h"
#include "../../pipelines/implementations/vertexInputs/Vertex.h"
#include <vulkan/vulkan_raii.hpp>
#include <memory>
#include <vector>

namespace vke {

  class CommandBuffer;
  class DeltaMushPipeline;
  class LogicalDevice;
  class Mesh;
  class Model;
  class SkinningPipeline;
  class SmoothNormalsPipeline;

  // The posed geometry of one skinned object: re-skins every submesh in compute
  // and refits its bottom-level acceleration structure over the result.
  //
  // Belongs to a RenderObject rather than a Model, because the pose does -- two
  // objects can share one Model and stand in different poses. Every pass writes
  // the one buffer *both* render paths read, so the two cannot disagree about
  // where the surface is.
  class SkinnedGeometry {
  public:
    // `rayTracing` gates the acceleration structures only. Skinning always runs:
    // the raster path draws from the same buffer.
    SkinnedGeometry(std::shared_ptr<LogicalDevice> logicalDevice,
                    const vk::CommandPool& commandPool,
                    std::shared_ptr<Model> model,
                    bool rayTracing);

    ~SkinnedGeometry();

    // The palette write happens immediately, and there is one palette buffer
    // rather than one per frame in flight -- safe only because RenderingManager
    // waits on the offscreen submission every frame.
    void update(const CommandBuffer& commandBuffer,
                const std::vector<DualQuaternion>& palette);

    [[nodiscard]] vk::AccelerationStructureKHR getBLAS(size_t meshIndex) const;

    // Device-local, so nothing reads posed vertices back to the host.
    [[nodiscard]] vk::Buffer getPosedBuffer(size_t meshIndex) const;

    [[nodiscard]] uint32_t getVertexCount(size_t meshIndex) const;

  private:
    // One posed copy of a submesh: its bind-pose source, its posed output, the
    // static tables the normals pass gathers over, and its own updatable
    // acceleration structure with the scratch that structure refits through.
    // The scratch is per submesh because refits recorded into one command
    // buffer run concurrently, and concurrent builds may not share scratch.
    struct Submesh {
      uint32_t vertexCount = 0;
      uint32_t primitiveCount = 0;

      // Bind pose, uploaded once and never written again.
      vk::raii::Buffer bindBuffer = nullptr;
      vk::raii::DeviceMemory bindBufferMemory = nullptr;

      vk::raii::Buffer vertexBuffer = nullptr;
      vk::raii::DeviceMemory vertexBufferMemory = nullptr;

      // Vertex -> the vertex it geometrically *is*. A texture seam gives one
      // point several vertices so each side can carry its own UV; every pass
      // reasoning about neighbourhoods indexes through this so they move as one.
      vk::raii::Buffer weldedIndexBuffer = nullptr;
      vk::raii::DeviceMemory weldedIndexMemory = nullptr;

      // Welded vertex -> incident triangles, as one run each into `adjacency`.
      // Gathered over rather than scattered with atomics: float atomics
      // accumulate in nondeterministic order, and two render paths reading one
      // buffer can only agree if it is bit-reproducible.
      vk::raii::Buffer adjacencyOffsetBuffer = nullptr;
      vk::raii::DeviceMemory adjacencyOffsetMemory = nullptr;
      vk::raii::Buffer adjacencyBuffer = nullptr;
      vk::raii::DeviceMemory adjacencyMemory = nullptr;

      // Indices as a storage buffer. Mesh owns an index buffer already, but as
      // an index buffer; the normals pass reads it as structured data.
      vk::raii::Buffer indexStorageBuffer = nullptr;
      vk::raii::DeviceMemory indexStorageMemory = nullptr;

      // Not the same as the vertices' own normals: the difference between the
      // two is exactly the smoothing that has to survive posing.
      vk::raii::Buffer bindNormalBuffer = nullptr;
      vk::raii::DeviceMemory bindNormalMemory = nullptr;

      // The Laplacian passes ping-pong between these, so no pass reads a value
      // another invocation is writing. An even count lands in A, which is what
      // the bake and apply stages read.
      vk::raii::Buffer smoothBufferA = nullptr;
      vk::raii::DeviceMemory smoothMemoryA = nullptr;
      vk::raii::Buffer smoothBufferB = nullptr;
      vk::raii::DeviceMemory smoothMemoryB = nullptr;

      // Offset from the smoothed bind surface, in world space, and the normal it
      // is transported from. Written once by the bake.
      vk::raii::Buffer deltaBuffer = nullptr;
      vk::raii::DeviceMemory deltaMemory = nullptr;
      vk::raii::Buffer bindSmoothBuffer = nullptr;
      vk::raii::DeviceMemory bindSmoothMemory = nullptr;

      vk::raii::Buffer blasBuffer = nullptr;
      vk::raii::DeviceMemory blasBufferMemory = nullptr;
      vk::raii::AccelerationStructureKHR blas = nullptr;

      vk::raii::Buffer scratchBuffer = nullptr;
      vk::raii::DeviceMemory scratchBufferMemory = nullptr;

      vk::Buffer indexBuffer = nullptr;

      vk::DescriptorSet skinSet = nullptr;
      vk::DescriptorSet normalSet = nullptr;

      // The same buffers with the two smoothing ones swapped -- the ping-pong is
      // alternating sets, not alternating bindings.
      vk::DescriptorSet mushSetAB = nullptr;
      vk::DescriptorSet mushSetBA = nullptr;
    };

    std::shared_ptr<LogicalDevice> m_logicalDevice;
    vk::CommandPool m_commandPool;

    std::shared_ptr<Model> m_model;

    std::vector<Submesh> m_submeshes;

    // Host visible: it is rewritten every frame and is a few kilobytes, so a
    // staging copy would cost more than it saves.
    vk::raii::Buffer m_paletteBuffer = nullptr;
    vk::raii::DeviceMemory m_paletteBufferMemory = nullptr;

    vk::raii::DescriptorPool m_descriptorPool = nullptr;
    vk::raii::DescriptorSetLayout m_skinLayout = nullptr;
    vk::raii::DescriptorSetLayout m_normalLayout = nullptr;
    vk::raii::DescriptorSetLayout m_mushLayout = nullptr;

    std::unique_ptr<SkinningPipeline> m_skinPipeline;
    std::unique_ptr<SmoothNormalsPipeline> m_normalPipeline;
    std::unique_ptr<DeltaMushPipeline> m_mushPipeline;

    bool m_rayTracing = false;

    // The first pass has to be a full build; every pass after it refits, which
    // is far cheaper and is what a smoothly changing pose wants.
    bool m_built = false;

    void createSubmesh(Submesh& submesh, const Mesh& mesh);

    void createPalette();

    void createDescriptors();

    void writeDescriptors();

    // Shared by the bake and the per-frame update: Delta Mush is only exact at
    // bind pose if the two filter the surface identically.
    void recordSmoothing(const CommandBuffer& commandBuffer) const;

    // Runs once, at load. Poses through an *identity palette* rather than
    // reading the bind buffer directly, so the bake sees exactly what the
    // runtime sees at bind pose -- including whatever `applyFlex` does there.
    void bakeDeltas();

    // Shared by the build and the refit: only the vertex data moves between.
    void describeGeometry(const Submesh& submesh,
                          vk::AccelerationStructureGeometryTrianglesDataKHR& trianglesData,
                          vk::AccelerationStructureGeometryKHR& geometry,
                          vk::AccelerationStructureBuildGeometryInfoKHR& buildGeometryInfo) const;
  };

} // namespace vke

#endif //VKE_SKINNEDGEOMETRY_H
