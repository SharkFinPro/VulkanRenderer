#ifndef VKE_MODELBUFFERS_H
#define VKE_MODELBUFFERS_H

#include "components/logicalDevice/MemoryRecovery.h"
#include "components/logicalDevice/PooledMemory.h"
#include "components/pipelines/implementations/vertexInputs/Vertex.h"
#include <vulkan/vulkan_raii.hpp>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>

namespace vke {

  class LogicalDevice;
  struct UploadBlasBuild;

  // The geometry of a model from its finest resident level on, to be put in buffers
  struct ModelGeometryView {
    std::span<const Vertex> vertices;
    std::span<const uint32_t> indices;
    // Where the finest level's triangles are in the indices
    uint32_t firstIndex = 0;
    uint32_t indexCount = 0;

    [[nodiscard]] vk::DeviceSize byteCount() const;
  };

  // Members are destroyed in reverse order: the acceleration structure, then its buffer, then the memory
  struct ModelBlas {
    PooledMemory memory;
    vk::raii::Buffer buffer = nullptr;
    vk::raii::AccelerationStructureKHR handle = nullptr;
    // Of the handle, asked of the device once when it is made: the TLAS names it for every instance, every frame
    vk::DeviceAddress address = 0;
  };

  // What the GPU has of a model: all that draws and rays read. Another number of levels is another one of these, so
  // that the frames in flight keep the last.
  struct ModelBuffers {
    PooledMemory vertexMemory;
    vk::raii::Buffer vertices = nullptr;

    PooledMemory indexMemory;
    vk::raii::Buffer indices = nullptr;

    // The coarser levels' indices where they came after the model itself, else they are in indices
    PooledMemory lodMemory;
    vk::raii::Buffer lodIndices = nullptr;

    // Of the vertices and of the finest level's first index; 0 when ray tracing is unsupported
    vk::DeviceAddress vertexAddress = 0;
    vk::DeviceAddress indexAddress = 0;

    uint32_t vertexCount = 0;
    // The finest level's
    uint32_t indexCount = 0;

    // Of the finest level, on a device that ray traces
    ModelBlas blas;

    [[nodiscard]] uint64_t byteCount() const;

    // The finest level as acceleration structure triangles
    [[nodiscard]] vk::AccelerationStructureGeometryTrianglesDataKHR getTriangles() const;
  };

  // Empty buffers for the geometry
  [[nodiscard]] ModelBuffers createModelBuffers(const std::shared_ptr<LogicalDevice>& logicalDevice,
                                                const ModelGeometryView& geometry,
                                                MemoryRecovery recovery);

  // What the build of a model's acceleration structure takes until it is compacted
  struct BlasBuildBytes {
    uint64_t storage = 0;
    uint64_t scratch = 0;
  };

  // Of an acceleration structure with so many triangles; nothing on a device without
  [[nodiscard]] BlasBuildBytes getBlasBuildBytes(const LogicalDevice& logicalDevice,
                                                 uint32_t vertexCount,
                                                 uint32_t triangleCount);

  // Of structures whose vertices move, which are refitted to them
  constexpr vk::BuildAccelerationStructureFlagsKHR s_refitBlasFlags =
    vk::BuildAccelerationStructureFlagBitsKHR::ePreferFastTrace |
    vk::BuildAccelerationStructureFlagBitsKHR::eAllowUpdate;

  struct RefitBlasSizes {
    vk::DeviceSize storage = 0;
    vk::DeviceSize buildScratch = 0;
    vk::DeviceSize refitScratch = 0;
  };

  // Of a structure with s_refitBlasFlags; nothing on a device without
  [[nodiscard]] RefitBlasSizes getRefitBlasSizes(const LogicalDevice& logicalDevice,
                                                 uint32_t vertexCount,
                                                 uint32_t triangleCount);

  // Not built, which the first build of it that is recorded does (SkinTracer)
  [[nodiscard]] ModelBlas createRefitBlas(const std::shared_ptr<LogicalDevice>& logicalDevice,
                                          const RefitBlasSizes& sizes);

  // Creates the buffers' acceleration structure and what the upload queue needs to build it
  [[nodiscard]] UploadBlasBuild createModelBlas(const std::shared_ptr<LogicalDevice>& logicalDevice,
                                                ModelBuffers& buffers,
                                                MemoryRecovery recovery);

  // Room for the compacted copy of an acceleration structure. Nothing when it would save too little for the work, or
  // there is no memory for it: the one that was built works as well, only larger.
  [[nodiscard]] std::optional<ModelBlas> createCompactedBlas(const std::shared_ptr<LogicalDevice>& logicalDevice,
                                                             const ModelBlas& built,
                                                             vk::DeviceSize compactedSize);

  // 0 while the query was not written, which it never waits for
  [[nodiscard]] vk::DeviceSize readCompactedSize(const LogicalDevice& logicalDevice,
                                                 vk::QueryPool queryPool);

  [[nodiscard]] vk::raii::QueryPool createCompactedSizeQuery(const LogicalDevice& logicalDevice);

  // Uploads the geometry and, on a device that ray traces, builds the acceleration structure, in one submission that is
  // waited for; a second one compacts it when that is worth it
  [[nodiscard]] ModelBuffers uploadModel(const std::shared_ptr<LogicalDevice>& logicalDevice,
                                         vk::CommandPool commandPool,
                                         const ModelGeometryView& geometry,
                                         MemoryRecovery recovery);

} // namespace vke

#endif //VKE_MODELBUFFERS_H
