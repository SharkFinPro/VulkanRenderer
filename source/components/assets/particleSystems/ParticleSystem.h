#ifndef VKE_PARTICLESYSTEM_H
#define VKE_PARTICLESYSTEM_H

#include "components/logicalDevice/PooledMemory.h"
#include "ParticleBounds.h"
#include "ParticleEmitterClock.h"
#include "ParticleEmitterDescription.h"
#include "ParticleExclusion.h"
#include "ParticleParams.h"
#include "components/logicalDevice/DeviceObject.h"
#include "components/renderingManager/ViewMask.h"
#include "ParticleSystemSubmission.h"
#include <glm/mat4x4.hpp>
#include <glm/vec3.hpp>
#include <vulkan/vulkan_raii.hpp>
#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <vector>

namespace vke {

  class DescriptorAllocator;
  class DescriptorSet;
  class LogicalDevice;
  class Texture2D;

  // One live particle as a readback found it, in the system's simulation space (world, or the emitter's local space)
  struct ParticleSnapshot {
    uint32_t slot = 0;
    glm::vec3 position { 0.0f };
    float age = 0.0f;
    glm::vec3 velocity { 0.0f };
    float lifetime = 0.0f;
    float size = 0.0f;
    float rotation = 0.0f;
    float angularVelocity = 0.0f;
    float random = 0.0f; // the particle's own random number in [0, 1)
  };

  // Particles simulated and drawn on the GPU from a ParticleEmitterDescription. The application advances it with its
  // own clock (advance) and submits it each frame (Renderer3D::renderParticleSystem); the engine reads no clock. The
  // simulation runs on frames the system is submitted, so an unsubmitted system stands still and catches up in one
  // step. Each step lists the dead slots and spawns into them, so a full system drops new spawns and keeps its live
  // particles; only live particles are drawn.
  // See docs/architecture/resources.md.
  class ParticleSystem final : public DeviceObject {
  public:
    ParticleSystem(const std::shared_ptr<LogicalDevice>& logicalDevice,
                   const std::shared_ptr<DescriptorAllocator>& descriptorAllocator,
                   vk::DescriptorSetLayout descriptorSetLayout,
                   const ParticleEmitterDescription& description,
                   uint32_t seed);

    ~ParticleSystem() override;

    // Validates first (std::invalid_argument, the system unchanged). Keeps the clock's time, and the live particles
    // keep simulating under the new description; a different space converts them at the next step (clearing them
    // when the model has no inverse). A different maxParticles reallocates the buffers (the old ones are retired, not
    // waited on) and clears the particles. A change that can grow the bound (particleBoundsCanGrow) draws the system in
    // every view (getWorldBounds is empty) until its old particles are gone (ParticleBoundsTracker). Any other change,
    // such as color or texture alone, keeps the bounds.
    void setDescription(const ParticleEmitterDescription& description);

    [[nodiscard]] const ParticleEmitterDescription& getDescription() const;

    // Boxes in world space the particles do not enter, at most MAX_PARTICLE_EXCLUSION_VOLUMES; empty removes them.
    // Validates first (std::invalid_argument, the system unchanged). They hold from the next simulated step, also for
    // the particles already alive, and are kept over restart and setDescription. A particle whose path enters a box
    // dies, so thin boxes stop particles too. Only the particle's own motion counts as its path: a box, or the model of
    // a local space system, that moves farther in a step than the box is thick can pass over a particle. Only particle
    // centers are tested: make a box larger by half a sprite.
    void setExclusionVolumes(std::span<const ParticleExclusionVolume> volumes);

    [[nodiscard]] std::span<const ParticleExclusionVolume> getExclusionVolumes() const;

    // Advances the emitter by seconds of the application's clock (finite and at least 0; 0 freezes the system). Steps
    // add up until the system next simulates.
    void advance(float seconds);

    void play();
    void stop();

    // Clears every particle and starts at time 0, prewarmed again when the description asks.
    void restart();

    [[nodiscard]] bool isPlaying() const;

    // Not looping, past its duration and no particle left: nothing spawned but not yet simulated, and an alive count
    // read back from a step after which nothing spawned. A system not simulated since its last restart or
    // reallocation is never finished.
    [[nodiscard]] bool isFinished() const;
    [[nodiscard]] float getTime() const;

    // Read back from the GPU, up to the frames in flight late while the system is submitted every frame; 0 right after a
    // restart or a reallocation. It never goes back to an older step's count.
    [[nodiscard]] uint32_t getAliveCount() const;

    [[nodiscard]] uint32_t getSeed() const;

    // Asks for a copy of the particles after the next simulated step, for tests and tools; nothing waits for it. A
    // different maxParticles drops a pending request and an untaken result; a restart keeps them. Each system that
    // reads back holds a dedicated host-visible allocation, so keep it to a few.
    void requestReadback();

    // The live particles of the requested step in slot order, once its frame has finished: when the system is next
    // simulated in the same frame slot (frames in flight later while it is submitted every frame). nullopt before
    // that; taking the result clears it, and a newer one replaces an untaken one.
    [[nodiscard]] std::optional<std::vector<ParticleSnapshot>> takeReadback();

    // Asks for the sorted list of the particle readback's step, as the first view among views that sorts the system in
    // that frame wrote it, in creation order (by default the first view that sorts it; View::getViewMask names one
    // view); for tests and tools, and taken alongside the readback it belongs to (call requestReadback too). The same
    // limits as requestReadback. A system that none of those views sorts that frame (additive, not drawn there, or the
    // view not rendered for want of area) has none.
    void requestSortReadback(ViewMask views = ViewMask::all());

    // The slots of the live particles in the order that view draws them, farthest first, once the readback's frame has
    // finished; nullopt before that and when the step had no sort. Taking it clears it.
    [[nodiscard]] std::optional<std::vector<uint32_t>> takeSortReadback();

    // Engine side: once per frame for a submitted system, before compute is recorded. Takes the frame slot's alive
    // readback, resets its counters, writes this step's parameters for the frame and picks the input buffer. sorts:
    // the frame's particle sorting (Renderer3D::sortsParticlesThisFrame), which the slot's sort list is sized for.
    void prepareSimulation(uint32_t currentFrame,
                           const glm::mat4& modelMatrix,
                           bool sorts = true);

    // Whether prepareSimulation ran this frame, so the frame's buffer holds this frame's particles; only such systems
    // are drawn. Renderer3D ends the frame with endFrame.
    [[nodiscard]] bool isSimulatedThisFrame() const;
    void endFrame();

    // A world-space box that holds every quad of every live particle, as of the latest prepareSimulation (see
    // ParticleBounds.h); a view whose frustum misses it can skip the draw. Empty: draw it in every view, because the
    // box cannot vouch for the particles yet (no step, a new description, or a change of simulation space).
    [[nodiscard]] std::optional<AABB> getWorldBounds() const;

    [[nodiscard]] vk::DescriptorSet getDescriptorSet(uint32_t currentFrame) const;

    // The frame's counters, whose head is the indirect draw of its live particles (ParticleCounters)
    [[nodiscard]] vk::Buffer getCounterBuffer(uint32_t currentFrame) const;

    // Where the frame's live count is copied to after its step, a uint32_t the next prepareSimulation of the slot reads
    struct CountReadback {
      vk::Buffer buffer;
      vk::DeviceSize offset = 0;
    };

    [[nodiscard]] CountReadback getCountReadback(uint32_t currentFrame) const;

    // The spawns of the step prepareSimulation last wrote, for the spawn pass's dispatch
    [[nodiscard]] uint32_t getStepSpawnCount() const;

    // The frame's simulation output, and the buffer a readback copies it into this frame (null when none does)
    [[nodiscard]] vk::Buffer getParticleBuffer(uint32_t currentFrame) const;
    [[nodiscard]] vk::Buffer getReadbackBuffer() const;
    [[nodiscard]] vk::DeviceSize getParticleBufferSize() const;

    // The frame's list of the live particles in a view's drawing order, written by the sort for each view in turn
    // (binding 6 of the set), and the buffer a sort readback copies it into: the first call of a frame whose step wants
    // one, from a view the request names (view is that view's mask), gives it, any other gives a null buffer. Engine
    // side.
    [[nodiscard]] vk::Buffer getSortBuffer(uint32_t currentFrame) const;
    [[nodiscard]] vk::Buffer claimSortReadbackBuffer(ViewMask view);

    // Whether a view of this frame may still claim it, so that the views must be recorded in order
    [[nodiscard]] bool wantsSortReadback() const;
    [[nodiscard]] vk::DeviceSize getSortBufferSize() const;

    [[nodiscard]] uint32_t getCapacity() const;

    [[nodiscard]] bool isAdditive() const;

    // Where Renderer3D::renderParticleSystem last put the system among its frame's submissions, which is where it
    // looks for a second submission of the frame rather than through all of them. Engine side.
    [[nodiscard]] uint32_t getSubmissionHint() const { return m_submissionHint; }
    void setSubmissionHint(const uint32_t index) { m_submissionHint = index; }

  protected:
    // The descriptor set is shut down on its own.
    void destroyVulkanObjects() override;

  private:
    // A frame slot's sort list, in memory of its own so that it can be given up while nothing sorts
    struct SortBuffer {
      PooledMemory memory;
      vk::raii::Buffer buffer = nullptr;
      vk::DeviceSize bytes = 0;
    };

    // Per frame slot, in two ranges of device memory for the whole system, the sort lists and the count readback apart.
    // Destroyed member by member in reverse order, buffers before the memory they are bound to.
    struct FrameBuffers {
      PooledMemory deviceMemory; // particles and index lists
      PooledMemory hostMemory;   // parameters and counters, mapped while it lives
      std::vector<vk::raii::Buffer> particleBuffers;
      std::vector<vk::raii::Buffer> indexBuffers;
      std::vector<SortBuffer> sortBuffers;
      std::vector<vk::raii::Buffer> paramsBuffers;
      std::vector<vk::raii::Buffer> counterBuffers;
      std::vector<void*> paramsMapped;
      std::vector<void*> counterMapped;
      PooledMemory countMemory; // the live counts copied out of the counters, one per frame slot
      vk::raii::Buffer countBuffer = nullptr;
      uint32_t* countMapped = nullptr;
    };

    // Host-visible copy of one frame's particles; destroyed in reverse order, the buffer before its memory
    struct ReadbackBuffer {
      PooledMemory memory;
      vk::raii::Buffer buffer = nullptr;
      void* mapped = nullptr;
      uint32_t capacity = 0;
    };

    ParticleEmitterClock m_clock;
    uint32_t m_seed = 0;
    uint32_t m_framesInFlight = 0;

    std::shared_ptr<DescriptorAllocator> m_descriptorAllocator;
    vk::DescriptorSetLayout m_descriptorSetLayout;

    std::shared_ptr<DescriptorSet> m_descriptorSet;

    FrameBuffers m_buffers;
    std::vector<vk::DescriptorBufferInfo> m_paramsBufferInfos;
    std::vector<vk::DescriptorBufferInfo> m_particleBufferInfos;
    std::vector<vk::DescriptorBufferInfo> m_indexBufferInfos;
    std::vector<vk::DescriptorBufferInfo> m_sortBufferInfos;
    std::vector<vk::DescriptorBufferInfo> m_counterBufferInfos;

    ParticleFrameHistory m_history;
    std::vector<uint32_t> m_boundInput; // per frame slot: the buffer binding 1 of its set points at
    // per frame slot: the texture binding 5 of its set holds, kept alive while it does
    std::vector<std::shared_ptr<Texture2D>> m_boundTextures;
    std::vector<uint32_t> m_boundTextureVersions; // Texture::getImageVersion of each when it was bound

    uint32_t m_capacity = 0;
    uint32_t m_aliveCount = 0;
    uint32_t m_submissionHint = 0;

    // What the next simulated step does
    float m_pendingSeconds = 0.0f;
    float m_spawnWindow = 0.0f;
    uint32_t m_pendingSpawn = 0;
    bool m_pendingClear = false;
    // The simulation space the buffer's particles are in; a step into another space converts them
    ParticleSimulationSpace m_particleSpace = ParticleSimulationSpace::world;
    bool m_simulatedThisFrame = false;

    ParticleBoundsTracker m_worldBounds;

    std::vector<ParticleExclusionVolume> m_exclusions;
    std::vector<glm::dmat4> m_exclusionsFromWorld; // particleExclusionFromWorld of each
    std::array<glm::mat4, MAX_PARTICLE_EXCLUSION_VOLUMES> m_stepExclusions {};

    uint32_t m_stepSpawnCount = 0;

    ReadbackBuffer m_readback;
    bool m_readbackRequested = false;
    bool m_readbackRecordedThisFrame = false;
    std::optional<uint32_t> m_readbackSlot; // the frame slot whose step the readback buffer holds, until taken
    std::optional<std::vector<ParticleSnapshot>> m_readbackResult;

    // The sorted list's readback: asked for (by the views named), wanted by this frame's step, claimed by one of those
    // views' sort this frame, and then held in m_sortReadback for the frame slot m_readbackSlot names
    ReadbackBuffer m_sortReadback;
    ViewMask m_sortReadbackViews;
    ViewMask m_sortReadbackWantedViews;
    bool m_sortReadbackRequested = false;
    bool m_sortReadbackWanted = false;
    bool m_sortReadbackClaimed = false;
    bool m_sortReadbackHeld = false;
    std::optional<std::vector<uint32_t>> m_sortReadbackResult;
    uint32_t m_generation = 0;

    [[nodiscard]] FrameBuffers allocateBuffers(uint32_t capacity) const;

    // Creates the frame's buffers, not yet bound to memory
    void createUnboundBuffers(FrameBuffers& buffers,
                              uint32_t capacity) const;

    void adoptBuffers(FrameBuffers&& buffers,
                      uint32_t capacity);

    void createDescriptorSet();

    [[nodiscard]] SortBuffer createSortBuffer(vk::DeviceSize bytes) const;

    // Zeroed, and mapped while the buffers live
    void createCountReadback(FrameBuffers& buffers) const;

    // Gives the slot, which the GPU is done with, a sort list of the capacity or, while nothing sorts, of one entry
    void resizeSortBuffer(uint32_t currentFrame,
                          bool sorts);

    // Takes the slot's alive readback when it is current, then resets the slot's counters for the step
    void resetCounters(uint32_t currentFrame);

    // Points the slot's input binding at the buffer holding the latest particles
    void bindInput(uint32_t currentFrame,
                   uint32_t input);

    // Points the slot's sprite binding at the description's texture when the slot does not hold it, or its image,
    // already
    void bindTexture(uint32_t currentFrame);

    // Throws std::invalid_argument when this device cannot hold capacity particles
    void requireCapacitySupported(uint32_t capacity) const;

    void retireBuffers();

    // The next step spawns what an emitter that always ran would have alive, when the description asks for a prewarm
    void armPrewarm();

    // The step's conversion of the live particles into the description's space; sets clear instead when there is none
    [[nodiscard]] std::optional<glm::mat4> takeSpaceConversion(const glm::mat4& modelMatrix,
                                                               bool& clear);

    // The step's matrices from its simulation space to each exclusion volume's unit box, in m_stepExclusions
    [[nodiscard]] std::span<const glm::mat4> stepExclusions(const glm::mat4& modelMatrix);

    // Takes a finished readback of the slot, then starts the requested one in it
    void updateReadback(uint32_t currentFrame);

    void retireReadback();

    // Makes sure the sort readback buffer holds the current capacity's list
    void prepareSortReadbackBuffer();

    // Drops what a sort readback asked for or holds
    void resetSortReadback();

    void resetPending();
  };

} // vke

#endif //VKE_PARTICLESYSTEM_H
