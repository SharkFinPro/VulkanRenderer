#ifndef VKE_SKINNINGPASS_H
#define VKE_SKINNINGPASS_H

#include "components/pipelines/uniformBuffers/MappedStorageBuffer.h"
#include "utilities/SubmissionWatch.h"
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
  // rigs whose pose changed have, and each once more when it stops while a view writes velocity (SkinHistory); any
  // other frame records nothing.
  class SkinningPass {
  public:
    struct Frame {
      // Of those in flight
      uint32_t index = 0;
      // Of all
      uint64_t count = 0;
      // Whether a view writes velocity
      bool velocity = false;
    };

    explicit SkinningPass(std::shared_ptr<LogicalDevice> logicalDevice);

    // Before the first pass that reads vertices, on the queue of all that do and outside rendering. A rig may be there
    // several times.
    void record(const CommandBuffer& commandBuffer,
                const SkinningPipeline& pipeline,
                std::span<const std::shared_ptr<RiggedObject>> rigs,
                const Frame& frame);

    // Once what record recorded is submitted. Without it, the next frame skins every rig anew.
    void submitted();

    // At the start of each frame, whether or not it records
    void beginFrame();

  private:
    // What the rigs skinned in a frame are posed by. Each has a matrix for every joint and then its shapes' weights,
    // which fill up whole matrices.
    struct PoseInputs {
      MappedStorageBuffer buffer;
      vk::DeviceAddress address = 0;
    };

    std::shared_ptr<LogicalDevice> m_logicalDevice;

    // All that read the vertices: draws and, on a device that ray traces, acceleration structure builds and hit shaders
    vk::PipelineStageFlags2 m_readerStages;

    // One per frame in flight
    std::vector<PoseInputs> m_poseInputs;

    SubmissionWatch m_submissions;

    struct Change {
      const RiggedObject* rig = nullptr;
      // Whether its vertices are to say how far they moved
      bool moved = false;
    };

    // Those to skin this frame, each once
    std::vector<Change> m_changed;

    // Has rigs whose vertices, or acceleration structures, a frame that was never submitted may have been to write
    // start over
    void renewLost(std::span<const std::shared_ptr<RiggedObject>> rigs) const;

    // How many matrices a rig's joints and weights take
    [[nodiscard]] static size_t countMatrices(const RiggedObject& rig);

    // How many those rigs take at most whose vertices are to be written
    [[nodiscard]] static size_t countPendingMatrices(std::span<const std::shared_ptr<RiggedObject>> rigs,
                                                     bool velocity);

    // Lists the rigs whose vertices are to be written, which they then count as, and counts all as drawn
    void collectChanged(std::span<const std::shared_ptr<RiggedObject>> rigs,
                        const Frame& frame);

    void reserve(PoseInputs& inputs,
                 size_t matrixCount) const;

    void skinChanged(const CommandBuffer& commandBuffer,
                     const SkinningPipeline& pipeline,
                     const PoseInputs& inputs) const;
  };

} // namespace vke

#endif //VKE_SKINNINGPASS_H
