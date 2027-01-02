#ifndef VKE_MODEL_H
#define VKE_MODEL_H

#include "ModelBuffers.h"
#include "ModelFile.h"
#include "ModelLevels.h"
#include "ModelSource.h"
#include "components/logicalDevice/DeviceObject.h"
#include "components/logicalDevice/MemoryRecovery.h"
#include "components/pipelines/implementations/vertexInputs/Vertex.h"
#include "utilities/Bounds.h"
#include "utilities/GeometryDemand.h"
#include <glm/gtc/quaternion.hpp>
#include <glm/vec3.hpp>
#include <vulkan/vulkan_raii.hpp>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <vector>

namespace vke {

  class CommandBuffer;
  class LogicalDevice;
  class SkinGeometry;
  class UploadQueue;
  struct UploadBlasBuild;
  struct UploadState;

  // Which levels to load a model with
  struct ModelLevelsNeeded {
    // The finest it may have
    uint32_t finest = 0;
    // What they may take. The model gets the finest level that fits, and the ones that never leave whatever this says.
    uint64_t maxBytes = std::numeric_limits<uint64_t>::max();
    // The same with what only making them takes
    uint64_t maxPeakBytes = std::numeric_limits<uint64_t>::max();
    std::shared_ptr<DerivedDataCache> cache;
    // Whether the CPU keeps the geometry whatever the cache has
    bool keepsGeometry = false;
  };

  // How the last change of a model's resident levels stands, whether the application asked for it or the engine did
  enum class ResidentLevelsStatus : uint8_t {
    // None was asked for
    none,
    // Under way. Losing levels waits here for memory too, and does not fail without it.
    changing,
    // The model holds what was asked for
    complete,
    // The model stays as it is: its geometry is no longer in the cache, and its file cannot be read or is another model
    // now. Asking again reads it again.
    sourceFailed,
    // The model stays as it is: there was no memory for more levels
    outOfMemory
  };

  // A triangle mesh with its coarser levels of detail, of which the GPU holds all, or all but the finest few when device
  // memory is short (ResidencyManager). What it lacks is drawn, traced and picked at the finest level it has. Changing
  // them replaces the buffers (ModelStreamer).
  class Model : public DeviceObject {
  public:
    Model(const std::shared_ptr<LogicalDevice>& logicalDevice,
          const vk::CommandPool& commandPool,
          const char* path,
          glm::vec3 rotation,
          const ModelLevelsNeeded& needed = {});

    Model(const std::shared_ptr<LogicalDevice>& logicalDevice,
          const vk::CommandPool& commandPool,
          const char* path,
          glm::quat orientation,
          const ModelLevelsNeeded& needed = {});

    // The same model as from the file's path
    Model(const std::shared_ptr<LogicalDevice>& logicalDevice,
          const vk::CommandPool& commandPool,
          ModelFile file,
          const ModelLevelsNeeded& needed = {});

    Model(const std::shared_ptr<LogicalDevice>& logicalDevice,
          const vk::CommandPool& commandPool,
          std::span<const Vertex> vertices,
          std::span<const uint32_t> indices,
          const ModelLevelsNeeded& needed = {});

    // A copy of a skinned mesh to be posed: the skin's triangles over vertices of its own, which hold nothing until the
    // skinning pass wrote them. Its bounds are what setBounds last said. Its geometry is the skin's at rest, and
    // SkinTracer builds its acceleration structure. Everything draws, traces and picks it at the one level that
    // setPosedLevel last said, which it has as its finest resident one, and it reports no coarser ones to choose from.
    Model(const std::shared_ptr<LogicalDevice>& logicalDevice,
          std::shared_ptr<const SkinGeometry> skin);

    ~Model() override;

    // Binds the buffers and draws instanceCount instances of a level of detail (0 is the model itself, getLodCount()
    // the coarsest), or of the finest resident one where that is coarser. firstInstance reaches the vertex shader as
    // gl_InstanceIndex, which the object pipelines use as the index into the frame's draw slots.
    void draw(const std::shared_ptr<CommandBuffer>& commandBuffer,
              uint32_t firstInstance = 0,
              uint32_t instanceCount = 1,
              uint32_t level = 0) const;

    // The whole model on the CPU, as it was loaded, whatever the GPU holds. A model from a file lets go of it once its
    // levels of detail were made and the derived data cache is known to have it. The first call of this, getVertices or
    // getIndices reads it again then, on the calling thread: some milliseconds per hundred thousand triangles from the
    // cache, or as long as importing the file where the entry is gone. From then on it stays for good, so later calls
    // cost nothing and references last as long as the model. Call it once after loading, or set
    // EngineConfig::Assets::Residency::keepModelGeometry, where that would come at a bad time. Throws std::runtime_error
    // when neither the cache nor the file has the model any more. Any thread.
    [[nodiscard]] const std::shared_ptr<const ModelGeometry>& getGeometry() const;

    // How many levels coarser than the model itself can be drawn; 0 until they were made and uploaded
    // (AssetManager::updateLevels), and for good when the model is small or there was no memory for them.
    [[nodiscard]] uint32_t getLodCount() const;

    // The squared error of each of those levels in the model's units, level 1 first (LodSelection.h)
    [[nodiscard]] std::span<const float> getLodErrorsSquared() const;

    // The error of a level in the model's units; 0 for level 0
    [[nodiscard]] float getLodError(uint32_t level) const;

    // The finest level the GPU holds, 0 for the model itself
    [[nodiscard]] uint32_t getFinestResidentLevel() const;

    [[nodiscard]] ResidentLevelsStatus getResidentLevelsStatus() const;

    // Of the model itself, whatever is resident
    [[nodiscard]] uint32_t getTriangleCount() const;

    // Of the vertices, indices and acceleration structure the GPU holds
    [[nodiscard]] uint64_t getResidentBytes() const;

    // For the renderer, which notes the level it chose for every object of the model
    [[nodiscard]] GeometryDemand& getDemand();

    [[nodiscard]] vk::AccelerationStructureKHR getBLAS() const;

    // The device address of getBLAS(), kept from when it was made
    [[nodiscard]] vk::DeviceAddress getBLASAddress() const;

    // Goes up whenever any model's buffers, addresses, triangle count or acceleration structure are replaced, which no
    // render object's revision tells
    [[nodiscard]] static uint64_t getBufferReplacements();

    // Goes up whenever any model's getLodCount may have changed, which no render object's revision tells
    [[nodiscard]] static uint64_t getLevelCountChanges();

    // How many triangles the acceleration structure has: those of the finest resident level
    [[nodiscard]] uint32_t getTracedTriangleCount() const;

    // Those triangles, for a build that places a copy of them itself. Only on a device that ray traces.
    [[nodiscard]] vk::AccelerationStructureGeometryTrianglesDataKHR getTriangles() const;

    // Whether it is a posed copy of a skinned mesh
    [[nodiscard]] bool isSkinned() const;

    // Whether its vertices say how far they moved since the frame before (SkinHistory)
    [[nodiscard]] bool hasSkinMotion() const;

    // Device addresses of the vertex buffer and of those triangles' indices, for shaders that read them directly; 0 when
    // ray tracing is unsupported, but for the vertices of a skinned mesh.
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

    // How far at least the texture coordinates move over one unit of the surface, squared; 0 when that is not known
    // (UvDensity.h)
    [[nodiscard]] float getUvDensitySquared() const;

  protected:
    void destroyVulkanObjects() override;

  private:
    friend class ModelLodBuilder;
    friend class ModelStreamer;
    friend class ResidencyManager;
    friend class RiggedObject;

    // The buffers that take the place of the model's once everything is in them
    struct Change {
      enum class Stage : uint8_t {
        uploading,
        // The acceleration structure is built, and how small it can be is on its way
        measuring,
        compacting
      };

      ModelBuffers buffers;
      // Of the acceleration structure, until the last part takes it along. Made with the buffers, so that a change that
      // lacks memory lacks it before anything is uploaded.
      std::shared_ptr<UploadBlasBuild> build;
      // The build's scratch memory, while there is some
      uint64_t scratchBytes = 0;
      uint32_t finest = 0;
      // Of the vertices, then the indices
      uint64_t uploadedBytes = 0;
      Stage stage = Stage::uploading;
      vk::raii::QueryPool compactedSizeQuery = nullptr;
      ModelBlas compacted;
      std::shared_ptr<UploadState> upload;
    };

    // Whether it is known by now which coarser levels there are, if any
    bool m_levelsSettled = false;

    // Mutable, as reading the geometry again is no change anyone sees. Guarded by m_sourceMutex, which is never held for
    // longer than a copy.
    mutable ModelSource m_source;
    mutable std::mutex m_sourceMutex;
    // One caller of getGeometry reads it, and the others wait for that
    mutable std::mutex m_loadMutex;
    // Set by whoever asked for the geometry, which may keep references to it. The source's geometry is there then and
    // never changes again.
    mutable std::atomic<bool> m_keepsSource = false;
    // What it keeps until the cache has it
    SourceHold m_sourceHold;

    // Has the indices and the geometry of one that is posed; null for any other
    std::shared_ptr<const SkinGeometry> m_skin;

    AABB m_bounds;
    float m_uvDensitySquared = 0.0f;
    bool m_doubleSided = false;
    float m_alphaCutoff = 0.0f;

    // The model itself, then the coarser levels once they are known
    std::vector<ModelLevel> m_levels;
    std::vector<float> m_lodErrorsSquared;

    ModelBuffers m_buffers;
    // Whether a change made the buffers. Frames in flight may still write them then, also when none draws the model.
    bool m_streamed = false;
    // Where each level's indices are in the buffer that has them
    std::vector<uint32_t> m_firstIndices;

    // Set while the queue may write into the levels' index buffer or has; ready once all of the levels can be drawn
    std::shared_ptr<UploadState> m_lodUpload;

    std::optional<Change> m_change;

    // What LogicalDevice counts for this model
    uint64_t m_countedResidentBytes = 0;
    uint64_t m_countedFullBytes = 0;

    // From here to the change's id is what ResidencyManager reads of thousands of models, so it is close together
    GeometryDemand m_demand;
    uint32_t m_finestLevel = 0;

    // ModelStreamer's, kept here so that it need not search for them. The id is that of its change while the status is
    // changing.
    ResidentLevelsStatus m_residentLevelsStatus = ResidentLevelsStatus::none;
    uint64_t m_changeId = 0;

    // ResidencyManager's
    std::optional<uint32_t> m_residencyIndex;

    // Of a skinned mesh in its pose. Its object's revision is to tell of it.
    void setBounds(const AABB& bounds);

    // As setBounds: has it drawn, traced and picked at a level of the skin's. Its acceleration structure is then to be
    // built anew.
    void setPosedLevel(uint32_t level);

    // As setBounds. Returns whether it is another value.
    bool setSkinMotion(bool moved);

    bool m_skinMotion = false;

    // Its bounds and its texture density
    void measureGeometry();

    // Uploads the geometry and builds the acceleration structure, and waits for both
    void createBuffers(vk::CommandPool commandPool,
                       const ModelLevelsNeeded& needed);

    // Makes the levels and uploads those from the first that may be loaded on. Returns false, having done nothing, when
    // that is the model itself.
    [[nodiscard]] bool createCoarserBuffers(vk::CommandPool commandPool,
                                            const ModelLevelsNeeded& needed);

    // The finest of the levels that may be loaded
    [[nodiscard]] uint32_t chooseLevel(std::span<const ModelLevel> levels,
                                       const ModelLevelsNeeded& needed) const;

    // Whether the level and all coarser ones may be loaded
    [[nodiscard]] bool fits(std::span<const ModelLevel> levels,
                            uint32_t finest,
                            const ModelLevelsNeeded& needed) const;

    [[nodiscard]] ModelGeometryView viewOf(const PackedModel& packed) const;

    // Whether the coarser levels were loaded with the model
    [[nodiscard]] bool hasLevels() const;

    // Uploads count of the levels' indices from first on through the queue. For ModelLodBuilder, once per model from the
    // first index to the last, in as many calls as it likes; the model draws from the levels once the last ones arrived.
    // Returns false without memory for them, and the model is then drawn whole for good.
    [[nodiscard]] bool uploadLods(const MadeLevels& made,
                                  size_t first,
                                  size_t count,
                                  UploadQueue& uploadQueue);

    void createLodBuffer(const MadeLevels& made);

    void setLevels(std::vector<ModelLevel> levels);

    void enqueueLodIndices(const ModelLods& lods,
                           size_t first,
                           size_t count,
                           UploadQueue& uploadQueue) const;

    // Drops the levels and what the queue still has of them. The frame being recorded and those in flight may copy into
    // the buffer.
    void dropLods();

    // For jobs, and whatever else reads it without holding the mutex
    [[nodiscard]] ModelSource getSource() const;

    // Keeps what the levels are made of again, all of it until the cache has some
    void settleSource(MadeLevels& made);

    // Lets go of what the cache has once it said how that went, and returns it to be freed elsewhere
    [[nodiscard]] ReleasedSource releaseSource();

    // The steps of a change of the resident levels, for ModelStreamer. Until finishChange the model shows what it did.
    // Dropping the model at any step is safe.

    // Creates everything for the levels packed but what their parts are staged in. Returns false without memory for that.
    [[nodiscard]] bool beginChange(const PackedModel& packed);

    [[nodiscard]] uint64_t getChangeBytesLeft(const PackedModel& packed) const;

    // Of all it has allocated beside what is resident; 0 without one
    [[nodiscard]] uint64_t getChangeBytes() const;

    // Enqueues at most allowedBytes more of the geometry, and with the last of it the build. Returns false without
    // memory to stage that in, and the change is then dropped.
    [[nodiscard]] bool uploadChange(const PackedModel& packed,
                                    uint64_t allowedBytes,
                                    UploadQueue& uploadQueue);

    void enqueueChange(const PackedModel& packed,
                       uint64_t bytes,
                       UploadQueue& uploadQueue);

    // Whether all of the change can be shown. Compacts its acceleration structure first, frames after it was built.
    [[nodiscard]] bool isChangeReady(UploadQueue& uploadQueue);

    [[nodiscard]] bool compactChange(UploadQueue& uploadQueue);

    // Shows the new buffers. Between the upload queue's beginFrame and the first command of the frame.
    void finishChange();

    void dropChange();

    // Shows the levels packed when it returns, having waited for the GPU. Not while a change is under way. Returns
    // false, with the model as it was, without memory for them.
    [[nodiscard]] bool changeNow(const PackedModel& packed,
                                 vk::CommandPool commandPool);

    void show(ModelBuffers buffers,
              uint32_t finest);

    // What the GPU holds with this level as the finest, by what it holds now
    [[nodiscard]] uint64_t estimateBytes(uint32_t finest) const;

    // Tells the device's statistics how much of the model is resident
    void updateResidentBytes();
  };

} // namespace vke

#endif //VKE_MODEL_H
