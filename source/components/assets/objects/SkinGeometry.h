#ifndef VKE_SKINGEOMETRY_H
#define VKE_SKINGEOMETRY_H

#include "ModelBuffers.h"
#include "ModelLevels.h"
#include "ModelLod.h"
#include "RiggedModelFile.h"
#include "RigSmoothing.h"
#include "components/logicalDevice/DeviceObject.h"
#include "components/logicalDevice/PooledMemory.h"
#include <vulkan/vulkan_raii.hpp>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <vector>

namespace vke {

  class LogicalDevice;

  // The smoothed skin of a mesh (RigSmoothing.h)
  struct SkinSmoothing {
    bool isSmoothed = false;
    // Of the arrays of its SmoothedSkin
    vk::DeviceAddress vertices = 0;
    vk::DeviceAddress points = 0;
    vk::DeviceAddress parts = 0;
    // What of it measureSmoothingMargin takes
    float largestOffset = 0.0f;
    std::vector<float> shapeLengths;
  };

  // What every posed copy of a rig's skinned mesh is made from: its vertices at rest, which shape keys and joints move
  // them and its triangles. Nothing changes after it was made. Each Model made of it has its own vertices, which the
  // skinning pass writes (SkinningPass).
  class SkinGeometry final : public DeviceObject {
  public:
    // Uploads the skin, which requireRig takes, and waits for that. lods are the coarser levels of its geometry, maybe
    // none, and smoothed what smoothSkin made of it.
    SkinGeometry(const std::shared_ptr<LogicalDevice>& logicalDevice,
                 vk::CommandPool commandPool,
                 RigSkin skin,
                 SmoothedSkin smoothed,
                 const ModelLods& lods);

    ~SkinGeometry() override;

    // On the CPU, with its vertices in the order of the levels (SkinLevels.h)
    [[nodiscard]] const RigSkin& getSkin() const;

    [[nodiscard]] std::span<const SkinJoint> getJoints() const;

    [[nodiscard]] const SkinShapes& getShapes() const;

    [[nodiscard]] uint32_t getVertexCount() const;

    // The skin itself, then its coarser levels: how many of the vertices, from the first on, each has
    [[nodiscard]] std::span<const ModelLevel> getLevels() const;

    // The squared errors of the coarser ones in the skin's units (LodSelection.h)
    [[nodiscard]] std::span<const float> getLodErrorsSquared() const;

    // Of all levels (firstPackedIndex)
    [[nodiscard]] vk::Buffer getIndices() const;

    // Device addresses, for the skinning shader
    [[nodiscard]] vk::DeviceAddress getRestAddress() const;

    [[nodiscard]] vk::DeviceAddress getInfluencesAddress() const;

    // SkinShapes::firstDeltas and SkinShapes::deltas; 0 where no shape key moves a vertex
    [[nodiscard]] vk::DeviceAddress getFirstShapeDeltasAddress() const;

    [[nodiscard]] vk::DeviceAddress getShapeDeltasAddress() const;

    [[nodiscard]] const SkinSmoothing& getSmoothing() const;

    // Of all levels' triangles, for acceleration structures and hit shaders; 0 when ray tracing is unsupported
    [[nodiscard]] vk::DeviceAddress getIndexAddress() const;

    // Of the acceleration structure of each posed copy while it has that level, which is never larger than that of a
    // finer one; nothing when ray tracing is unsupported
    [[nodiscard]] const RefitBlasSizes& getBlasSizes(uint32_t level) const;

  protected:
    void destroyVulkanObjects() override;

  private:
    // Memory first, so that a buffer goes before the memory bound to it
    struct GpuBuffers {
      PooledMemory restMemory;
      vk::raii::Buffer rest = nullptr;
      PooledMemory influenceMemory;
      vk::raii::Buffer influences = nullptr;
      PooledMemory firstDeltaMemory;
      vk::raii::Buffer firstDeltas = nullptr;
      PooledMemory deltaMemory;
      vk::raii::Buffer deltas = nullptr;
      PooledMemory indexMemory;
      vk::raii::Buffer indices = nullptr;
      PooledMemory smoothingMemory;
      vk::raii::Buffer smoothing = nullptr;
      vk::DeviceAddress restAddress = 0;
      vk::DeviceAddress influencesAddress = 0;
      vk::DeviceAddress firstDeltasAddress = 0;
      vk::DeviceAddress deltasAddress = 0;
      vk::DeviceAddress indexAddress = 0;
    };

    RigSkin m_skin;
    GpuBuffers m_buffers;
    std::vector<ModelLevel> m_levels;
    std::vector<float> m_lodErrorsSquared;
    // By level
    std::vector<RefitBlasSizes> m_blasSizes;
    // Of all levels, until they are uploaded
    std::vector<uint32_t> m_indices;
    SkinSmoothing m_smoothing;
    // The arrays of the smoothing buffer one after another, until they are uploaded
    std::vector<std::byte> m_smoothingBytes;
    int64_t m_countedBytes = 0;

    void createBuffers();

    void createSmoothing(const SmoothedSkin& smoothed);

    void upload(vk::CommandPool commandPool) const;
  };

} // namespace vke

#endif //VKE_SKINGEOMETRY_H
