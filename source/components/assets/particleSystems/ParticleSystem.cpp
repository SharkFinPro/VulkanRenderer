#include "ParticleSystem.h"
#include "components/logicalDevice/LogicalDevice.h"
#include "components/physicalDevice/PhysicalDevice.h"
#include "components/pipelines/descriptorSets/DescriptorSet.h"
#include "components/pipelines/implementations/vertexInputs/EmitterParticle.h"
#include "components/pipelines/uniformBuffers/UniformBuffer.h"
#include "utilities/Buffers.h"
#include <algorithm>
#include <array>
#include <cstring>
#include <stdexcept>
#include <string>

namespace vke {
  namespace {
    vk::WriteDescriptorSet storageBufferWrite(const vk::DescriptorSet descriptorSet,
                                              const uint32_t binding,
                                              const vk::DescriptorBufferInfo& bufferInfo)
    {
      return {
        .dstSet = descriptorSet,
        .dstBinding = binding,
        .dstArrayElement = 0,
        .descriptorCount = 1,
        .descriptorType = vk::DescriptorType::eStorageBuffer,
        .pBufferInfo = &bufferInfo
      };
    }
  }

  ParticleSystem::ParticleSystem(const std::shared_ptr<LogicalDevice>& logicalDevice,
                                 const std::shared_ptr<DescriptorAllocator>& descriptorAllocator,
                                 const vk::DescriptorSetLayout descriptorSetLayout,
                                 const ParticleEmitterDescription& description,
                                 const uint32_t seed)
    : DeviceObject(logicalDevice),
      m_clock(description), // validates before anything is allocated
      m_seed(seed),
      m_framesInFlight(logicalDevice->getMaxFramesInFlight()),
      m_descriptorAllocator(descriptorAllocator),
      m_descriptorSetLayout(descriptorSetLayout),
      m_paramsUniform(std::make_shared<UniformBuffer>(logicalDevice, sizeof(ParticleParams))),
      m_history(logicalDevice->getMaxFramesInFlight()),
      m_pendingClear(true)
  {
    requireCapacitySupported(description.maxParticles);

    adoptBuffers(allocateBuffers(description.maxParticles), description.maxParticles);

    createDescriptorSet();

    armPrewarm();
  }

  ParticleSystem::~ParticleSystem()
  {
    if (!m_logicalDevice)
    {
      return;
    }

    retireBuffers();
  }

  void ParticleSystem::destroyVulkanObjects()
  {
    m_descriptorSet.reset();

    for (size_t i = 0; i < m_buffers.aliveMapped.size(); ++i)
    {
      m_buffers.aliveMemory[i].unmapMemory();
    }

    m_buffers.aliveMapped.clear();
    m_buffers.aliveBuffers.clear();
    m_buffers.aliveMemory.clear();
    m_buffers.particleBuffers.clear();
    m_buffers.particleMemory.clear();
    m_particleBufferInfos.clear();
    m_aliveBufferInfos.clear();

    m_paramsUniform.reset();
    m_descriptorAllocator.reset();
  }

  void ParticleSystem::setDescription(const ParticleEmitterDescription& description)
  {
    validateParticleEmitterDescription(description);

    const bool reallocate = description.maxParticles != m_capacity;

    if (!reallocate)
    {
      m_clock.setDescription(description);

      return;
    }

    requireActive("ParticleSystem::setDescription");

    requireCapacitySupported(description.maxParticles);

    // Allocated first, so a failure leaves the system as it was
    FrameBuffers fresh = allocateBuffers(description.maxParticles);

    m_clock.setDescription(description);

    retireBuffers();
    adoptBuffers(std::move(fresh), description.maxParticles);
    createDescriptorSet();

    m_history.invalidate();
    m_aliveCount = 0;
    m_pendingClear = true;
    m_ringHead = 0;

    resetPending();
    armPrewarm();
  }

  const ParticleEmitterDescription& ParticleSystem::getDescription() const
  {
    return m_clock.getDescription();
  }

  void ParticleSystem::advance(const float seconds)
  {
    const uint32_t spawn = m_clock.advance(seconds);

    m_pendingSeconds += seconds;
    m_pendingSpawn = std::min(m_capacity, m_pendingSpawn + spawn);
  }

  void ParticleSystem::play()
  {
    m_clock.play();
  }

  void ParticleSystem::stop()
  {
    m_clock.stop();
  }

  void ParticleSystem::restart()
  {
    m_clock.restart();
    m_history.invalidate();

    m_aliveCount = 0;
    m_pendingClear = true;

    resetPending();
    armPrewarm();
  }

  bool ParticleSystem::isPlaying() const
  {
    return m_clock.isPlaying();
  }

  bool ParticleSystem::isFinished() const
  {
    return m_clock.isFinished(m_aliveCount) && m_pendingSpawn == 0 && !m_history.hasUnreadReadback();
  }

  float ParticleSystem::getTime() const
  {
    return m_clock.getTime();
  }

  uint32_t ParticleSystem::getAliveCount() const
  {
    return m_aliveCount;
  }

  uint32_t ParticleSystem::getSeed() const
  {
    return m_seed;
  }

  void ParticleSystem::prepareSimulation(const uint32_t currentFrame,
                                         const glm::mat4& modelMatrix)
  {
    requireActive("ParticleSystem::prepareSimulation");

    // This slot's previous frame has finished, so its alive counter is final and the GPU is done with it
    void* const aliveCounter = m_buffers.aliveMapped[currentFrame];

    if (m_history.takeReadback(currentFrame))
    {
      std::memcpy(&m_aliveCount, aliveCounter, sizeof(uint32_t));
    }

    const uint32_t zero = 0;
    std::memcpy(aliveCounter, &zero, sizeof(uint32_t));

    const std::optional<uint32_t> input = m_history.beginSimulation(currentFrame);

    if (input && *input != m_boundInput[currentFrame])
    {
      m_boundInput[currentFrame] = *input;

      m_descriptorSet->updateDescriptorSet(currentFrame, [this, input](const vk::DescriptorSet set, size_t)
      {
        return storageBufferWrite(set, 1, m_particleBufferInfos[*input]);
      });
    }

    const ParticleStep step {
      .seconds = m_pendingSeconds,
      .spawnWindow = m_spawnWindow > 0.0f ? m_spawnWindow : m_pendingSeconds,
      .spawnStart = m_ringHead,
      .spawnCount = m_pendingSpawn,
      .generation = m_generation,
      .clear = m_pendingClear || !input
    };

    const ParticleParams params = packParticleParams(m_clock.getDescription(), step, modelMatrix, m_seed);

    m_paramsUniform->update(currentFrame, &params);

    m_ringHead = advanceParticleRing(m_ringHead, m_pendingSpawn, m_capacity);
    ++m_generation;
    m_pendingClear = false;
    m_simulatedThisFrame = true;

    resetPending();
  }

  bool ParticleSystem::isSimulatedThisFrame() const
  {
    return m_simulatedThisFrame;
  }

  void ParticleSystem::endFrame()
  {
    m_simulatedThisFrame = false;
  }

  vk::DescriptorSet ParticleSystem::getDescriptorSet(const uint32_t currentFrame) const
  {
    return m_descriptorSet->getDescriptorSet(currentFrame);
  }

  vk::Buffer ParticleSystem::getParticleBuffer(const uint32_t currentFrame) const
  {
    return *m_buffers.particleBuffers[currentFrame];
  }

  uint32_t ParticleSystem::getCapacity() const
  {
    return m_capacity;
  }

  bool ParticleSystem::isAdditive() const
  {
    return m_clock.getDescription().blend == ParticleBlend::additive;
  }

  ParticleSystem::FrameBuffers ParticleSystem::allocateBuffers(const uint32_t capacity) const
  {
    FrameBuffers buffers;

    const vk::DeviceSize particleBytes = static_cast<vk::DeviceSize>(capacity) * sizeof(EmitterParticle);

    for (uint32_t i = 0; i < m_framesInFlight; ++i)
    {
      Buffers::createBuffer(m_logicalDevice, particleBytes,
                            vk::BufferUsageFlagBits::eStorageBuffer | vk::BufferUsageFlagBits::eVertexBuffer,
                            vk::MemoryPropertyFlagBits::eDeviceLocal,
                            buffers.particleBuffers.emplace_back(nullptr),
                            buffers.particleMemory.emplace_back(nullptr));

      Buffers::createBuffer(m_logicalDevice, sizeof(uint32_t),
                            vk::BufferUsageFlagBits::eStorageBuffer,
                            vk::MemoryPropertyFlagBits::eHostVisible | vk::MemoryPropertyFlagBits::eHostCoherent,
                            buffers.aliveBuffers.emplace_back(nullptr),
                            buffers.aliveMemory.emplace_back(nullptr));

      void* const mapped = buffers.aliveMemory.back().mapMemory(0, sizeof(uint32_t));

      std::memset(mapped, 0, sizeof(uint32_t));

      buffers.aliveMapped.push_back(mapped);
    }

    return buffers;
  }

  void ParticleSystem::adoptBuffers(FrameBuffers&& buffers,
                                    const uint32_t capacity)
  {
    m_buffers = std::move(buffers);
    m_capacity = capacity;

    m_particleBufferInfos.clear();
    m_aliveBufferInfos.clear();

    for (uint32_t i = 0; i < m_framesInFlight; ++i)
    {
      m_particleBufferInfos.push_back({
        .buffer = *m_buffers.particleBuffers[i],
        .offset = 0,
        .range = static_cast<vk::DeviceSize>(capacity) * sizeof(EmitterParticle)
      });

      m_aliveBufferInfos.push_back({
        .buffer = *m_buffers.aliveBuffers[i],
        .offset = 0,
        .range = sizeof(uint32_t)
      });
    }
  }

  void ParticleSystem::createDescriptorSet()
  {
    m_descriptorSet = std::make_shared<DescriptorSet>(m_logicalDevice, m_descriptorAllocator, m_descriptorSetLayout);

    m_boundInput.assign(m_framesInFlight, 0);

    // Until a step says otherwise a slot reads the buffer of the slot before it
    m_descriptorSet->updateDescriptorSets([this](const vk::DescriptorSet set, const size_t frame)
    {
      const uint32_t previous = (static_cast<uint32_t>(frame) + m_framesInFlight - 1) % m_framesInFlight;

      m_boundInput[frame] = previous;

      return std::array<vk::WriteDescriptorSet, 4> {
        m_paramsUniform->getDescriptorSet(0, set, frame),
        storageBufferWrite(set, 1, m_particleBufferInfos[previous]),
        storageBufferWrite(set, 2, m_particleBufferInfos[frame]),
        storageBufferWrite(set, 3, m_aliveBufferInfos[frame])
      };
    });
  }

  void ParticleSystem::requireCapacitySupported(const uint32_t capacity) const
  {
    const vk::PhysicalDeviceLimits limits = m_logicalDevice->getPhysicalDevice()->getDeviceProperties().limits;

    const std::string problem = findParticleCapacityProblem(capacity, limits.maxStorageBufferRange,
                                                            limits.maxComputeWorkGroupCount[0]);

    if (!problem.empty())
    {
      throw std::invalid_argument(problem);
    }
  }

  void ParticleSystem::retireBuffers()
  {
    // Compute writes these buffers and the vertex input reads them, so frames in flight may still use them.
    m_logicalDevice->retireHandles(std::move(m_buffers));

    m_buffers = FrameBuffers {};
  }

  void ParticleSystem::armPrewarm()
  {
    const ParticleEmitterDescription& description = m_clock.getDescription();

    if (description.looping && description.prewarm)
    {
      m_pendingSpawn = prewarmSpawnCount(description);
      m_spawnWindow = description.duration;
    }
  }

  void ParticleSystem::resetPending()
  {
    m_pendingSeconds = 0.0f;
    m_spawnWindow = 0.0f;
    m_pendingSpawn = 0;
  }
} // vke
