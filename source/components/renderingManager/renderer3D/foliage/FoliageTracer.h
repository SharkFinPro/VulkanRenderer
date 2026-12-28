#ifndef VKE_FOLIAGETRACER_H
#define VKE_FOLIAGETRACER_H

#include "components/logicalDevice/PooledMemory.h"
#include "FoliageLayout.h"
#include <vulkan/vulkan_raii.hpp>
#include <cstdint>
#include <memory>
#include <vector>

namespace vke {

  class LogicalDevice;
  class PipelineManager;
  struct RenderInfo;
  class Texture;

  // What the foliage hit shaders read for one BLAS geometry; mirrors FoliageGeometryInfo in FoliageHit.glsl (16 bytes)
  struct FoliageGeometryInfo {
    vk::DeviceAddress vertices = 0;
    uint32_t firstVertex = 0;
    uint32_t textureIndex = 0;
  };

  static_assert(sizeof(FoliageGeometryInfo) == 16);

  // One geometry of the frame's foliage BLAS: a submission's triangles and the leaf texture they are cut out of
  struct TracedFoliageGeometry {
    FoliageGeometryRange range;
    const Texture* texture = nullptr;
  };

  // Turns a frame's foliage submissions into ray traced geometry. Each frame it records the kinds' generators, writing
  // every submission's world-space triangles into one vertex buffer, and a rebuild of one BLAS holding a geometry per
  // submission, which the ray tracer adds to its TLAS as a single non-opaque instance. The buffers and the BLAS are per
  // frame in flight and only replaced when a build outgrows them, so a steady scene allocates nothing.
  class FoliageTracer {
  public:
    explicit FoliageTracer(std::shared_ptr<LogicalDevice> logicalDevice);

    // Records this frame's generation and BLAS build into the frame's command buffer, outside any rendering, and orders
    // both before the TLAS build and the trace. Returns false when there is nothing to trace.
    [[nodiscard]] bool record(const RenderInfo* renderInfo,
                              const PipelineManager& pipelineManager,
                              const FoliageSubmissions& submissions);

    // As of the last record for the frame
    [[nodiscard]] vk::AccelerationStructureKHR getBLAS(uint32_t currentFrame) const;

    [[nodiscard]] vk::DeviceAddress getVertexAddress(uint32_t currentFrame) const;

    // The BLAS geometries in geometry index order, as of the last record
    [[nodiscard]] const std::vector<TracedFoliageGeometry>& getGeometries() const;

  private:
    struct DeviceBuffer {
      PooledMemory memory;
      vk::raii::Buffer buffer = nullptr;
      vk::DeviceSize size = 0;
      vk::DeviceAddress address = 0;
    };

    struct FrameResources {
      DeviceBuffer vertices;
      DeviceBuffer blasBuffer;
      // Declared after its buffer, so it is destroyed first
      vk::raii::AccelerationStructureKHR blas = nullptr;
      DeviceBuffer scratch;
    };

    std::shared_ptr<LogicalDevice> m_logicalDevice;

    std::vector<FrameResources> m_frameResources;

    // Rebuilt every record; their capacity is kept, so a frame allocates nothing
    std::vector<FoliageGeometryRange> m_swordfernRanges;
    std::vector<TracedFoliageGeometry> m_geometries;
    std::vector<vk::AccelerationStructureGeometryKHR> m_buildGeometries;
    std::vector<vk::AccelerationStructureBuildRangeInfoKHR> m_buildRanges;
    std::vector<uint32_t> m_primitiveCounts;

    // Lays out every submission's triangles, filling the ranges and m_geometries; returns the vertex total
    [[nodiscard]] uint32_t layoutGeometries(const PipelineManager& pipelineManager,
                                            const FoliageSubmissions& submissions);

    void recordGenerators(const RenderInfo* renderInfo,
                          const PipelineManager& pipelineManager,
                          const FoliageSubmissions& submissions,
                          vk::DeviceAddress vertices) const;

    void recordBLASBuild(const RenderInfo* renderInfo,
                         FrameResources& frame);

    // Fills the build geometries, ranges and primitive counts from m_geometries
    void fillBuildGeometries(vk::DeviceAddress vertices);

    // Makes the frame's BLAS hold at least size bytes, retiring the old one
    void reserveBLAS(FrameResources& frame,
                     vk::DeviceSize size) const;

    // Grows the buffer to at least size, retiring the old one; contents are not kept
    void reserveBuffer(DeviceBuffer& buffer,
                       vk::DeviceSize size,
                       vk::BufferUsageFlags usage) const;

    static void recordGeneratedVerticesBarrier(const RenderInfo* renderInfo);

    static void recordBLASBuiltBarrier(const RenderInfo* renderInfo);
  };

} // namespace vke

#endif //VKE_FOLIAGETRACER_H
