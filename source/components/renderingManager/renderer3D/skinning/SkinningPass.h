#ifndef VKE_SKINNINGPASS_H
#define VKE_SKINNINGPASS_H

#include "components/pipelines/uniformBuffers/MappedStorageBuffer.h"
#include "components/renderingManager/LevelOfDetail.h"
#include "components/renderingManager/PoseUpdateRate.h"
#include "utilities/SkinHistory.h"
#include "utilities/SubmissionWatch.h"
#include <vulkan/vulkan_raii.hpp>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <vector>

namespace vke {

  class CommandBuffer;
  class JobPool;
  class LogicalDevice;
  class RiggedObject;
  class RigVisibility;
  class SkinningPipeline;
  struct LodCamera;

  // Has rigs take their new poses, and writes the vertices of the skinned ones in them, once for all passes and views of
  // the frame. It costs what the rigs have that took a pose and can be seen; any other frame records nothing.
  class SkinningPass {
  public:
    struct Frame {
      // Of all
      uint64_t count = 0;
      // Whether a view writes velocity
      bool velocity = false;
      // What the frame can show of a rig; null where it may be anything
      const RigVisibility* visibility = nullptr;
      LevelOfDetail levelOfDetail;
      // The views, allowing its pixel error; only read while levels are on
      std::span<const LodCamera> cameras;
    };

    struct PoseFrame {
      // As Frame's
      uint64_t count = 0;
      PoseUpdateRate rate;
      // The views, allowing an error of one pixel; only read while the rate is on
      std::span<const LodCamera> cameras;
      // May be null
      JobPool* pool = nullptr;
    };

    explicit SkinningPass(std::shared_ptr<LogicalDevice> logicalDevice);

    // Has the rigs whose turn it is take their new poses, so before anything in the frame reads their bounds and
    // matrices. A rig may be there several times.
    void takePoses(std::span<const std::shared_ptr<RiggedObject>> rigs,
                   const PoseFrame& frame);

    // Chooses the skins' levels of detail and what record is to do in this frame, after takePoses and before anything
    // reads the objects' flags, triangles or levels
    void prepare(std::span<const std::shared_ptr<RiggedObject>> rigs,
                 const Frame& frame);

    // Before the first pass that reads vertices, on the queue of all that do and outside rendering. frameInFlight is
    // the index of the one being recorded.
    void record(const CommandBuffer& commandBuffer,
                const SkinningPipeline& pipeline,
                uint32_t frameInFlight);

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
      PosedVertices::Range vertices;
    };

    // Those to skin this frame, each once
    std::vector<Change> m_changed;

    // The matrices those take
    size_t m_matrixCount = 0;

    // Reused: the rigs that take a pose this frame, each once
    std::vector<RiggedObject*> m_posed;

    // Has rigs whose vertices, or acceleration structures, a frame that was never submitted may have been to write
    // start over
    void renewLost(std::span<const std::shared_ptr<RiggedObject>> rigs) const;

    // How many matrices a rig's joints and weights take
    [[nodiscard]] static size_t countMatrices(const RiggedObject& rig);

    // From how many frames the rig takes one pose
    [[nodiscard]] static uint32_t intervalOf(const RiggedObject& rig,
                                             const PoseFrame& frame);

    // Whether the frame can show the rig as it is, or as its vertices still are
    [[nodiscard]] static bool isShown(const RiggedObject& rig,
                                      const Frame& frame);

    // Gives the rig's skin the coarsest level that looks the same in every view
    static void chooseLevel(RiggedObject& rig,
                            const Frame& frame);

    // Lists the rigs whose vertices are to be written, which they then count as, and counts all but those
    // that wait to be seen as drawn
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
