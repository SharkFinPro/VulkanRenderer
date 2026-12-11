#ifndef VKE_PARTICLESYSTEM_H
#define VKE_PARTICLESYSTEM_H

#include "ParticleEmitterClock.h"
#include "ParticleEmitterDescription.h"
#include "ParticleParams.h"
#include "components/logicalDevice/DeviceObject.h"
#include "ParticleSystemSubmission.h"
#include <glm/mat4x4.hpp>
#include <vulkan/vulkan_raii.hpp>
#include <cstdint>
#include <memory>
#include <vector>

namespace vke {

  class DescriptorAllocator;
  class DescriptorSet;
  class LogicalDevice;
  class UniformBuffer;

  // Particles simulated and drawn on the GPU from a ParticleEmitterDescription. The application advances it with its
  // own clock (advance) and submits it each frame (Renderer3D::renderParticleSystem); the engine reads no clock. The
  // simulation runs on frames the system is submitted, so an unsubmitted system stands still and catches up in one
  // step. Particles live in a ring of maxParticles slots: when it is full a step's new particles replace the oldest.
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
    // keep simulating under the new description. A different maxParticles reallocates the buffers (the old ones are
    // retired, not waited on) and clears the particles.
    void setDescription(const ParticleEmitterDescription& description);

    [[nodiscard]] const ParticleEmitterDescription& getDescription() const;

    // Advances the emitter by seconds of the application's clock (finite and at least 0; 0 freezes the system). Steps
    // add up until the system next simulates.
    void advance(float seconds);

    void play();
    void stop();

    // Clears every particle and starts at time 0, prewarmed again when the description asks.
    void restart();

    [[nodiscard]] bool isPlaying() const;

    // Not looping, past its duration and no particle left: nothing spawned but not yet simulated, and an alive count
    // read back from the latest simulated step. A system no longer submitted is never finished.
    [[nodiscard]] bool isFinished() const;
    [[nodiscard]] float getTime() const;

    // Read back from the GPU, up to the frames in flight late while the system is submitted every frame; 0 right after a
    // restart or a reallocation. It never goes back to an older step's count.
    [[nodiscard]] uint32_t getAliveCount() const;

    [[nodiscard]] uint32_t getSeed() const;

    // Engine side: once per frame for a submitted system, before compute is recorded. Takes the frame slot's alive
    // readback, writes this step's parameters for the frame and picks the input buffer.
    void prepareSimulation(uint32_t currentFrame,
                           const glm::mat4& modelMatrix);

    // Whether prepareSimulation ran this frame, so the frame's buffer holds this frame's particles; only such systems
    // are drawn. Renderer3D ends the frame with endFrame.
    [[nodiscard]] bool isSimulatedThisFrame() const;
    void endFrame();

    [[nodiscard]] vk::DescriptorSet getDescriptorSet(uint32_t currentFrame) const;

    // The frame's output, drawn as instances
    [[nodiscard]] vk::Buffer getParticleBuffer(uint32_t currentFrame) const;

    [[nodiscard]] uint32_t getCapacity() const;

    [[nodiscard]] bool isAdditive() const;

  protected:
    // The descriptor set and the uniform buffer are shut down on their own.
    void destroyVulkanObjects() override;

  private:
    // Destroyed member by member in reverse order, buffers before the memory they are bound to.
    struct FrameBuffers {
      std::vector<vk::raii::DeviceMemory> particleMemory;
      std::vector<vk::raii::Buffer> particleBuffers;
      std::vector<vk::raii::DeviceMemory> aliveMemory;
      std::vector<vk::raii::Buffer> aliveBuffers;
      std::vector<void*> aliveMapped;
    };

    ParticleEmitterClock m_clock;
    uint32_t m_seed = 0;
    uint32_t m_framesInFlight = 0;

    std::shared_ptr<DescriptorAllocator> m_descriptorAllocator;
    vk::DescriptorSetLayout m_descriptorSetLayout;

    std::shared_ptr<UniformBuffer> m_paramsUniform;
    std::shared_ptr<DescriptorSet> m_descriptorSet;

    FrameBuffers m_buffers;
    std::vector<vk::DescriptorBufferInfo> m_particleBufferInfos;
    std::vector<vk::DescriptorBufferInfo> m_aliveBufferInfos;

    ParticleFrameHistory m_history;
    std::vector<uint32_t> m_boundInput; // per frame slot: the buffer binding 1 of its set points at

    uint32_t m_capacity = 0;
    uint32_t m_aliveCount = 0;

    // What the next simulated step does
    float m_pendingSeconds = 0.0f;
    float m_spawnWindow = 0.0f;
    uint32_t m_pendingSpawn = 0;
    bool m_pendingClear = false;
    bool m_simulatedThisFrame = false;

    uint32_t m_ringHead = 0;
    uint32_t m_generation = 0;

    [[nodiscard]] FrameBuffers allocateBuffers(uint32_t capacity) const;

    void adoptBuffers(FrameBuffers&& buffers,
                      uint32_t capacity);

    void createDescriptorSet();

    // Throws std::invalid_argument when this device cannot hold capacity particles
    void requireCapacitySupported(uint32_t capacity) const;

    void retireBuffers();

    // The next step spawns one full cycle, spread over the duration, when the description asks for a prewarm
    void armPrewarm();

    void resetPending();
  };

} // vke

#endif //VKE_PARTICLESYSTEM_H
