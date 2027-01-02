#ifndef VKE_SKINNINGPASS_H
#define VKE_SKINNINGPASS_H

#include "components/pipelines/uniformBuffers/MappedStorageBuffer.h"
#include <vulkan/vulkan_raii.hpp>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <vector>

namespace vke {

  class CommandBuffer;
  class LogicalDevice;
  class RiggedObject;
  class SkinningPipeline;

  // Writes the vertices of skinned rigs in their poses, once for all passes and views of the frame. It costs what the
  // rigs whose pose changed have; a frame in which none did records nothing.
  class SkinningPass {
  public:
    explicit SkinningPass(std::shared_ptr<LogicalDevice> logicalDevice);

    // Before the first pass that reads vertices, on the queue of all that do and outside rendering. A rig may be there
    // several times.
    void record(const CommandBuffer& commandBuffer,
                const SkinningPipeline& pipeline,
                std::span<const std::shared_ptr<RiggedObject>> rigs,
                uint32_t currentFrame);

  private:
    struct JointMatrices {
      MappedStorageBuffer buffer;
      vk::DeviceAddress address = 0;
    };

    std::shared_ptr<LogicalDevice> m_logicalDevice;

    // One per frame in flight
    std::vector<JointMatrices> m_jointMatrices;

    // Those to skin this frame, each once
    std::vector<RiggedObject*> m_changed;

    // How many joints the rigs that are not in their pose have at most
    [[nodiscard]] static size_t countOutdatedJoints(std::span<const std::shared_ptr<RiggedObject>> rigs);

    // Lists the rigs that are not in their pose, which they then count as
    void collectChanged(std::span<const std::shared_ptr<RiggedObject>> rigs);

    void reserve(JointMatrices& matrices,
                 size_t count) const;

    void skinChanged(const CommandBuffer& commandBuffer,
                     const SkinningPipeline& pipeline,
                     const JointMatrices& matrices) const;
  };

} // namespace vke

#endif //VKE_SKINNINGPASS_H
