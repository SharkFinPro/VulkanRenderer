#ifndef VKE_SKINTRACER_H
#define VKE_SKINTRACER_H

#include "components/logicalDevice/PooledMemory.h"
#include "utilities/BlasRefits.h"
#include <vulkan/vulkan_raii.hpp>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <vector>

namespace vke {

  class CommandBuffer;
  class LogicalDevice;
  class Model;
  class RiggedObject;

  // Brings the acceleration structures of skinned rigs to the vertices SkinningPass wrote: refitted when the pose
  // changed, and built again now and then (BlasRefits). A frame without a changed pose records nothing. Only for
  // devices that ray trace.
  class SkinTracer {
  public:
    explicit SkinTracer(std::shared_ptr<LogicalDevice> logicalDevice);

    // In frames that trace, after the rigs were skinned and before the top level structure is built, on the same queue.
    // A rig may be there several times.
    void record(const CommandBuffer& commandBuffer,
                std::span<const std::shared_ptr<RiggedObject>> rigs);

  private:
    // One for all frames in flight, as the barrier before the builds orders what earlier frames did in it. The memory
    // is declared before the buffer bound to it, so the buffer is destroyed first.
    struct Scratch {
      PooledMemory memory;
      vk::raii::Buffer buffer = nullptr;
      size_t size = 0;
      vk::DeviceAddress address = 0;
    };

    std::shared_ptr<LogicalDevice> m_logicalDevice;

    Scratch m_scratch;

    // Of the batch being put together. Each build points at its geometry and its range, so these are filled only once
    // they have room for a whole frame's.
    std::vector<vk::AccelerationStructureGeometryKHR> m_geometries;
    std::vector<vk::AccelerationStructureBuildRangeInfoKHR> m_ranges;
    std::vector<vk::AccelerationStructureBuildGeometryInfoKHR> m_builds;
    std::vector<const vk::AccelerationStructureBuildRangeInfoKHR*> m_rangePointers;

    // Makes room for all rigs that are outdated, and returns how many they are at most
    [[nodiscard]] size_t reserve(std::span<const std::shared_ptr<RiggedObject>> rigs);

    void reserveScratch(size_t size);

    void addBuild(const Model& model,
                  BlasRefits::Action action,
                  vk::DeviceAddress scratch);

    // Records the builds added since the last call, after all before them
    void recordBatch(const CommandBuffer& commandBuffer);
  };

} // namespace vke

#endif //VKE_SKINTRACER_H
