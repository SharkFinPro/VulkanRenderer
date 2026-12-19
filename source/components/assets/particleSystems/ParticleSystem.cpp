#include "ParticleSystem.h"
#include "ParticleMotion.h"
#include "components/logicalDevice/LogicalDevice.h"
#include "components/physicalDevice/PhysicalDevice.h"
#include "components/assets/textures/Texture2D.h"
#include "components/pipelines/descriptorSets/DescriptorSet.h"
#include "utilities/Buffers.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <limits>
#include <stdexcept>
#include <string>
#include <utility>

namespace vke {
  namespace {
    static_assert(offsetof(ParticleCounters, vertexCount) == offsetof(vk::DrawIndirectCommand, vertexCount) &&
                  offsetof(ParticleCounters, instanceCount) == offsetof(vk::DrawIndirectCommand, instanceCount) &&
                  offsetof(ParticleCounters, firstVertex) == offsetof(vk::DrawIndirectCommand, firstVertex) &&
                  offsetof(ParticleCounters, firstInstance) == offsetof(vk::DrawIndirectCommand, firstInstance),
                  "the counters start with the indirect draw");

    bool isFinite(const glm::vec3& v)
    {
      return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
    }

    vk::DeviceSize particleBufferBytes(const uint32_t capacity)
    {
      return static_cast<vk::DeviceSize>(capacity) * PARTICLE_BYTES;
    }

    vk::DeviceSize indexBufferBytes(const uint32_t capacity)
    {
      return particleIndexCount(capacity) * sizeof(uint32_t);
    }

    vk::DeviceSize sortBufferBytes(const uint32_t capacity)
    {
      return particleSortBufferBytes(capacity);
    }

    ParticleSnapshot snapshotOf(const uint32_t slot,
                                const float* particle)
    {
      return {
        .slot = slot,
        .position = { particle[0], particle[1], particle[2] },
        .age = particle[3],
        .velocity = { particle[4], particle[5], particle[6] },
        .lifetime = particle[7],
        .size = particle[8],
        .rotation = particle[9],
        .angularVelocity = particle[10],
        .random = particle[11]
      };
    }

    // The live particles of a copied particle buffer, in slot order
    std::vector<ParticleSnapshot> readLiveParticles(const void* mapped,
                                                    const uint32_t capacity)
    {
      static_assert(PARTICLE_BYTES == 12 * sizeof(float));

      std::vector<ParticleSnapshot> particles;
      const auto* bytes = static_cast<const std::byte*>(mapped);

      for (uint32_t slot = 0; slot < capacity; ++slot)
      {
        std::array<float, 12> particle {};
        std::memcpy(particle.data(), bytes + static_cast<size_t>(slot) * PARTICLE_BYTES, PARTICLE_BYTES);

        if (particle[3] < particle[7])
        {
          particles.push_back(snapshotOf(slot, particle.data()));
        }
      }

      return particles;
    }

    // The slots of the sorted list's live entries; the dead ones, which come last, hold the dead key
    std::vector<uint32_t> readSortedSlots(const void* mapped,
                                          const uint32_t capacity)
    {
      std::vector<uint32_t> slots;
      const auto* entries = static_cast<const std::byte*>(mapped);

      for (uint32_t i = 0; i < particleSortCount(capacity); ++i)
      {
        std::array<uint32_t, 2> entry {};
        std::memcpy(entry.data(), entries + static_cast<size_t>(i) * PARTICLE_SORT_ENTRY_BYTES,
                    PARTICLE_SORT_ENTRY_BYTES);

        if (entry[0] == PARTICLE_SORT_DEAD_KEY)
        {
          break;
        }

        slots.push_back(entry[1]);
      }

      return slots;
    }

    vk::raii::Buffer createUnboundBuffer(const LogicalDevice& logicalDevice,
                                         const vk::DeviceSize size,
                                         const vk::BufferUsageFlags usage)
    {
      return logicalDevice.createBuffer({
        .size = size,
        .usage = usage,
        .sharingMode = vk::SharingMode::eExclusive
      });
    }

    // A type with the preferred properties as well when there is one, else one with the required properties
    uint32_t findPreferredMemoryType(const PhysicalDevice& physicalDevice,
                                     const uint32_t memoryTypeBits,
                                     const vk::MemoryPropertyFlags required,
                                     const vk::MemoryPropertyFlags preferred)
    {
      try
      {
        return physicalDevice.findMemoryType(memoryTypeBits, required | preferred);
      }
      catch (const std::runtime_error&)
      {
        return physicalDevice.findMemoryType(memoryTypeBits, required);
      }
    }

    // Binds every buffer to one new allocation of a memory type they all accept; returns each buffer's offset
    std::vector<vk::DeviceSize> bindToOneAllocation(const LogicalDevice& logicalDevice,
                                                    const std::vector<vk::raii::Buffer*>& buffers,
                                                    const vk::MemoryPropertyFlags required,
                                                    const vk::MemoryPropertyFlags preferred,
                                                    vk::raii::DeviceMemory& memory)
    {
      std::vector<vk::DeviceSize> offsets;
      vk::DeviceSize size = 0;
      uint32_t memoryTypeBits = ~0u;

      for (const vk::raii::Buffer* buffer : buffers)
      {
        const vk::MemoryRequirements requirements = buffer->getMemoryRequirements();

        size = (size + requirements.alignment - 1) / requirements.alignment * requirements.alignment;
        offsets.push_back(size);
        size += requirements.size;
        memoryTypeBits &= requirements.memoryTypeBits;
      }

      logicalDevice.allocateMemory({
        .allocationSize = size,
        .memoryTypeIndex = findPreferredMemoryType(*logicalDevice.getPhysicalDevice(), memoryTypeBits, required,
                                                   preferred)
      }, memory);

      for (size_t i = 0; i < buffers.size(); ++i)
      {
        buffers[i]->bindMemory(memory, offsets[i]);
      }

      return offsets;
    }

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
    retireReadback();
  }

  void ParticleSystem::destroyVulkanObjects()
  {
    m_descriptorSet.reset();
    m_boundTextures.clear();

    // Freeing the host memory unmaps it
    {
      const FrameBuffers destroyed = std::move(m_buffers);
      const ReadbackBuffer readback = std::move(m_readback);
      const ReadbackBuffer sortReadback = std::move(m_sortReadback);
    }

    m_readback = ReadbackBuffer {};
    m_sortReadback = ReadbackBuffer {};
    m_readbackSlot.reset();

    m_buffers = FrameBuffers {};
    m_paramsBufferInfos.clear();
    m_particleBufferInfos.clear();
    m_indexBufferInfos.clear();
    m_sortBufferInfos.clear();
    m_counterBufferInfos.clear();

    m_descriptorAllocator.reset();
  }

  void ParticleSystem::setDescription(const ParticleEmitterDescription& description)
  {
    validateParticleEmitterDescription(description);

    const bool reallocate = description.maxParticles != m_capacity;
    const float oldLifetime = m_clock.getDescription().lifetime.max;

    if (!reallocate)
    {
      m_clock.setDescription(description);
      holdBounds(std::max(oldLifetime, description.lifetime.max));

      return;
    }

    requireActive("ParticleSystem::setDescription");

    requireCapacitySupported(description.maxParticles);

    // Allocated first, so a failure leaves the system as it was
    FrameBuffers fresh = allocateBuffers(description.maxParticles);

    m_clock.setDescription(description);
    holdBounds(std::max(oldLifetime, description.lifetime.max));

    retireBuffers();
    adoptBuffers(std::move(fresh), description.maxParticles);
    createDescriptorSet();

    m_history.invalidate();
    m_aliveCount = 0;
    m_pendingClear = true;

    // The particles a pending or untaken readback would show are gone, and a copy may still be in flight
    m_readbackRequested = false;
    m_readbackSlot.reset();
    m_readbackResult.reset();
    resetSortReadback();
    retireReadback();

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
    // Saturating: the step keeps only the youngest spawns that fit (trimParticleSpawns)
    m_pendingSpawn = static_cast<uint32_t>(std::min<uint64_t>(std::numeric_limits<uint32_t>::max(),
                                                              static_cast<uint64_t>(m_pendingSpawn) + spawn));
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
    return m_clock.isFinished(m_aliveCount) && m_pendingSpawn == 0 && m_history.isCountSettled();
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

    resetCounters(currentFrame);
    updateReadback(currentFrame);

    const ParticleEmitterDescription& description = m_clock.getDescription();

    const ParticleSpawnSpan spawns = trimParticleSpawns(
      { .count = m_pendingSpawn, .window = m_spawnWindow > 0.0f ? m_spawnWindow : m_pendingSeconds },
      description.lifetime.max, m_capacity);

    const std::optional<uint32_t> input = m_history.beginSimulation(currentFrame, spawns.count > 0);

    if (input)
    {
      bindInput(currentFrame, *input);
    }

    bindTexture(currentFrame);

    bool clear = m_pendingClear || !input;
    const std::optional<glm::mat4> convert = takeSpaceConversion(modelMatrix, clear);

    const ParticleStep step {
      .seconds = m_pendingSeconds,
      .spawnWindow = spawns.window,
      .spawnCount = spawns.count,
      .generation = m_generation,
      .clear = clear,
      .convert = convert
    };

    const ParticleParams params = packParticleParams(description, step, modelMatrix, m_seed);

    std::memcpy(m_buffers.paramsMapped[currentFrame], &params, sizeof(ParticleParams));

    updateWorldBounds(modelMatrix, step.seconds, clear, convert.has_value());

    m_stepSpawnCount = spawns.count;
    ++m_generation;
    m_pendingClear = false;
    m_simulatedThisFrame = true;

    resetPending();
  }

  void ParticleSystem::updateWorldBounds(const glm::mat4& modelMatrix,
                                         const float seconds,
                                         const bool clear,
                                         const bool converted)
  {
    const ParticleEmitterDescription& description = m_clock.getDescription();

    m_simulatedTime += seconds;

    if (clear)
    {
      m_spawnHistory.clear();
    }

    if (converted)
    {
      holdBounds(description.lifetime.max);
    }

    AABB bounds;

    if (description.space == ParticleSimulationSpace::world)
    {
      m_spawnHistory.record(m_simulatedTime, transformAABB(particleSpawnBounds(description.shape), modelMatrix),
                            particleModelScale(modelMatrix));
      m_spawnHistory.expire(m_simulatedTime, description.lifetime.max);

      bounds = particleWorldBounds(description, m_spawnHistory);
    }
    else
    {
      bounds = particleWorldBounds(description, modelMatrix);
    }

    const bool finite = isFinite(bounds.min) && isFinite(bounds.max);

    m_worldBounds = m_simulatedTime >= m_boundedAfter && finite ? std::optional<AABB>(bounds) : std::nullopt;
  }

  void ParticleSystem::holdBounds(const float seconds)
  {
    m_boundedAfter = std::max(m_boundedAfter, m_simulatedTime + seconds);
    m_worldBounds.reset();
  }

  std::optional<AABB> ParticleSystem::getWorldBounds() const
  {
    return m_worldBounds;
  }

  std::optional<glm::mat4> ParticleSystem::takeSpaceConversion(const glm::mat4& modelMatrix,
                                                               bool& clear)
  {
    const ParticleSimulationSpace space = m_clock.getDescription().space;
    const ParticleSimulationSpace from = std::exchange(m_particleSpace, space);

    if (clear || from == space)
    {
      return std::nullopt;
    }

    // A model that cannot be inverted has no local space to move the particles into
    std::optional<glm::mat4> convert = particleSpaceConversion(from, space, modelMatrix);
    clear = !convert;

    return convert;
  }

  void ParticleSystem::resetCounters(const uint32_t currentFrame)
  {
    // This slot's previous frame has finished, so its counters are final and the GPU is done with them
    void* const counters = m_buffers.counterMapped[currentFrame];

    if (m_history.takeReadback(currentFrame))
    {
      std::memcpy(&m_aliveCount, static_cast<const char*>(counters) + offsetof(ParticleCounters, instanceCount),
                  sizeof(uint32_t));
    }

    std::memcpy(counters, &PARTICLE_COUNTERS_RESET, sizeof(ParticleCounters));
  }

  void ParticleSystem::bindInput(const uint32_t currentFrame,
                                 const uint32_t input)
  {
    if (input == m_boundInput[currentFrame])
    {
      return;
    }

    m_boundInput[currentFrame] = input;

    m_descriptorSet->updateDescriptorSet(currentFrame, [this, input](const vk::DescriptorSet set, size_t)
    {
      return storageBufferWrite(set, 1, m_particleBufferInfos[input]);
    });
  }

  void ParticleSystem::bindTexture(const uint32_t currentFrame)
  {
    const std::shared_ptr<Texture2D>& texture = m_clock.getDescription().texture;

    if (texture == m_boundTextures[currentFrame])
    {
      return;
    }

    m_boundTextures[currentFrame] = texture;

    // Without a texture the stale descriptor stays: the shader reads it only when the description has one
    if (texture)
    {
      m_descriptorSet->updateDescriptorSet(currentFrame, [&texture](const vk::DescriptorSet set, size_t)
      {
        return texture->getDescriptorSet(5, set);
      });
    }
  }

  bool ParticleSystem::isSimulatedThisFrame() const
  {
    return m_simulatedThisFrame;
  }

  void ParticleSystem::endFrame()
  {
    m_simulatedThisFrame = false;
    m_readbackRecordedThisFrame = false;
    m_sortReadbackWanted = false;
    m_sortReadbackClaimed = false;
  }

  void ParticleSystem::requestReadback()
  {
    m_readbackRequested = true;
  }

  std::optional<std::vector<ParticleSnapshot>> ParticleSystem::takeReadback()
  {
    return std::exchange(m_readbackResult, std::nullopt);
  }

  void ParticleSystem::requestSortReadback(const ViewMask views)
  {
    m_sortReadbackRequested = true;
    m_sortReadbackViews = views;
  }

  std::optional<std::vector<uint32_t>> ParticleSystem::takeSortReadback()
  {
    return std::exchange(m_sortReadbackResult, std::nullopt);
  }

  vk::Buffer ParticleSystem::getSortBuffer(const uint32_t currentFrame) const
  {
    return *m_buffers.sortBuffers[currentFrame];
  }

  vk::Buffer ParticleSystem::claimSortReadbackBuffer(const ViewMask view)
  {
    if (!m_sortReadbackWanted || m_sortReadbackClaimed || !m_sortReadbackWantedViews.includes(view))
    {
      return {};
    }

    m_sortReadbackClaimed = true;
    m_sortReadbackHeld = true;

    return *m_sortReadback.buffer;
  }

  vk::DeviceSize ParticleSystem::getSortBufferSize() const
  {
    return sortBufferBytes(m_capacity);
  }

  vk::Buffer ParticleSystem::getParticleBuffer(const uint32_t currentFrame) const
  {
    return *m_buffers.particleBuffers[currentFrame];
  }

  vk::Buffer ParticleSystem::getReadbackBuffer() const
  {
    return m_readbackRecordedThisFrame ? *m_readback.buffer : vk::Buffer {};
  }

  vk::DeviceSize ParticleSystem::getParticleBufferSize() const
  {
    return particleBufferBytes(m_capacity);
  }

  void ParticleSystem::updateReadback(const uint32_t currentFrame)
  {
    if (m_readbackSlot == currentFrame)
    {
      m_readbackResult = readLiveParticles(m_readback.mapped, m_readback.capacity);
      m_readbackSlot.reset();

      // A sort result pairs only with the particles read back in the same frame
      m_sortReadbackResult.reset();

      if (std::exchange(m_sortReadbackHeld, false))
      {
        m_sortReadbackResult = readSortedSlots(m_sortReadback.mapped, m_sortReadback.capacity);
      }
    }

    if (!m_readbackRequested || m_readbackSlot)
    {
      return;
    }

    if (m_readback.capacity != m_capacity)
    {
      retireReadback();

      Buffers::createBuffer(m_logicalDevice, particleBufferBytes(m_capacity), vk::BufferUsageFlagBits::eTransferDst,
                            vk::MemoryPropertyFlagBits::eHostVisible | vk::MemoryPropertyFlagBits::eHostCoherent,
                            m_readback.buffer, m_readback.memory);

      m_readback.mapped = m_readback.memory.mapMemory(0, vk::WholeSize);
      m_readback.capacity = m_capacity;
    }

    m_readbackRequested = false;
    m_readbackRecordedThisFrame = true;
    m_readbackSlot = currentFrame;

    if (m_sortReadbackRequested)
    {
      prepareSortReadbackBuffer();

      m_sortReadbackRequested = false;
      m_sortReadbackWanted = true;
      m_sortReadbackWantedViews = m_sortReadbackViews;
    }
  }

  void ParticleSystem::prepareSortReadbackBuffer()
  {
    if (m_sortReadback.capacity == m_capacity)
    {
      return;
    }

    if (m_sortReadback.capacity != 0)
    {
      m_logicalDevice->retireHandles(std::move(m_sortReadback));
    }

    m_sortReadback = ReadbackBuffer {};

    Buffers::createBuffer(m_logicalDevice, sortBufferBytes(m_capacity), vk::BufferUsageFlagBits::eTransferDst,
                          vk::MemoryPropertyFlagBits::eHostVisible | vk::MemoryPropertyFlagBits::eHostCoherent,
                          m_sortReadback.buffer, m_sortReadback.memory);

    m_sortReadback.mapped = m_sortReadback.memory.mapMemory(0, vk::WholeSize);
    m_sortReadback.capacity = m_capacity;
  }

  void ParticleSystem::resetSortReadback()
  {
    m_sortReadbackRequested = false;
    m_sortReadbackWanted = false;
    m_sortReadbackClaimed = false;
    m_sortReadbackHeld = false;
    m_sortReadbackResult.reset();
  }

  void ParticleSystem::retireReadback()
  {
    // A frame in flight may still copy into them
    if (m_readback.capacity != 0)
    {
      m_logicalDevice->retireHandles(std::move(m_readback));
    }

    if (m_sortReadback.capacity != 0)
    {
      m_logicalDevice->retireHandles(std::move(m_sortReadback));
    }

    m_readback = ReadbackBuffer {};
    m_sortReadback = ReadbackBuffer {};
  }

  vk::DescriptorSet ParticleSystem::getDescriptorSet(const uint32_t currentFrame) const
  {
    return m_descriptorSet->getDescriptorSet(currentFrame);
  }

  vk::Buffer ParticleSystem::getCounterBuffer(const uint32_t currentFrame) const
  {
    return *m_buffers.counterBuffers[currentFrame];
  }

  uint32_t ParticleSystem::getStepSpawnCount() const
  {
    return m_stepSpawnCount;
  }

  uint32_t ParticleSystem::getCapacity() const
  {
    return m_capacity;
  }

  bool ParticleSystem::isAdditive() const
  {
    return m_clock.getDescription().blend == ParticleBlend::additive;
  }

  void ParticleSystem::createUnboundBuffers(FrameBuffers& buffers,
                                            const uint32_t capacity) const
  {
    for (uint32_t i = 0; i < m_framesInFlight; ++i)
    {
      buffers.particleBuffers.push_back(createUnboundBuffer(*m_logicalDevice, particleBufferBytes(capacity),
                                                            vk::BufferUsageFlagBits::eStorageBuffer |
                                                            vk::BufferUsageFlagBits::eTransferSrc)); // readbacks
      buffers.indexBuffers.push_back(createUnboundBuffer(*m_logicalDevice, indexBufferBytes(capacity),
                                                         vk::BufferUsageFlagBits::eStorageBuffer));
      buffers.sortBuffers.push_back(createUnboundBuffer(*m_logicalDevice, sortBufferBytes(capacity),
                                                        vk::BufferUsageFlagBits::eStorageBuffer |
                                                        vk::BufferUsageFlagBits::eTransferSrc)); // sort readbacks
      buffers.paramsBuffers.push_back(createUnboundBuffer(*m_logicalDevice, sizeof(ParticleParams),
                                                          vk::BufferUsageFlagBits::eUniformBuffer));
      buffers.counterBuffers.push_back(createUnboundBuffer(*m_logicalDevice, sizeof(ParticleCounters),
                                                           vk::BufferUsageFlagBits::eStorageBuffer |
                                                           vk::BufferUsageFlagBits::eIndirectBuffer));
    }
  }

  ParticleSystem::FrameBuffers ParticleSystem::allocateBuffers(const uint32_t capacity) const
  {
    FrameBuffers buffers;

    createUnboundBuffers(buffers, capacity);

    std::vector<vk::raii::Buffer*> deviceBuffers;
    std::vector<vk::raii::Buffer*> hostBuffers;

    for (uint32_t i = 0; i < m_framesInFlight; ++i)
    {
      deviceBuffers.push_back(&buffers.particleBuffers[i]);
      deviceBuffers.push_back(&buffers.indexBuffers[i]);
      deviceBuffers.push_back(&buffers.sortBuffers[i]);
      hostBuffers.push_back(&buffers.paramsBuffers[i]);
      hostBuffers.push_back(&buffers.counterBuffers[i]);
    }

    bindToOneAllocation(*m_logicalDevice, deviceBuffers, vk::MemoryPropertyFlagBits::eDeviceLocal, {},
                        buffers.deviceMemory);

    // Device local when the device can map such memory, since every spawn takes a slot with atomics on the counters
    const std::vector<vk::DeviceSize> hostOffsets = bindToOneAllocation(
      *m_logicalDevice, hostBuffers,
      vk::MemoryPropertyFlagBits::eHostVisible | vk::MemoryPropertyFlagBits::eHostCoherent,
      vk::MemoryPropertyFlagBits::eDeviceLocal, buffers.hostMemory);

    auto* const mapped = static_cast<std::byte*>(buffers.hostMemory.mapMemory(0, vk::WholeSize));

    for (uint32_t i = 0; i < m_framesInFlight; ++i)
    {
      buffers.paramsMapped.push_back(mapped + hostOffsets[2 * i]);
      buffers.counterMapped.push_back(mapped + hostOffsets[2 * i + 1]);

      std::memcpy(buffers.counterMapped.back(), &PARTICLE_COUNTERS_RESET, sizeof(ParticleCounters));
    }

    return buffers;
  }

  void ParticleSystem::adoptBuffers(FrameBuffers&& buffers,
                                    const uint32_t capacity)
  {
    m_buffers = std::move(buffers);
    m_capacity = capacity;

    m_paramsBufferInfos.clear();
    m_particleBufferInfos.clear();
    m_indexBufferInfos.clear();
    m_sortBufferInfos.clear();
    m_counterBufferInfos.clear();

    for (uint32_t i = 0; i < m_framesInFlight; ++i)
    {
      m_paramsBufferInfos.push_back({
        .buffer = *m_buffers.paramsBuffers[i],
        .offset = 0,
        .range = sizeof(ParticleParams)
      });

      m_particleBufferInfos.push_back({
        .buffer = *m_buffers.particleBuffers[i],
        .offset = 0,
        .range = particleBufferBytes(capacity)
      });

      m_indexBufferInfos.push_back({
        .buffer = *m_buffers.indexBuffers[i],
        .offset = 0,
        .range = indexBufferBytes(capacity)
      });

      m_sortBufferInfos.push_back({
        .buffer = *m_buffers.sortBuffers[i],
        .offset = 0,
        .range = sortBufferBytes(capacity)
      });

      m_counterBufferInfos.push_back({
        .buffer = *m_buffers.counterBuffers[i],
        .offset = 0,
        .range = sizeof(ParticleCounters)
      });
    }
  }

  void ParticleSystem::createDescriptorSet()
  {
    m_descriptorSet = std::make_shared<DescriptorSet>(m_logicalDevice, m_descriptorAllocator, m_descriptorSetLayout);

    m_boundInput.assign(m_framesInFlight, 0);
    m_boundTextures.assign(m_framesInFlight, nullptr);

    // Until a step says otherwise a slot reads the buffer of the slot before it
    m_descriptorSet->updateDescriptorSets([this](const vk::DescriptorSet set, const size_t frame)
    {
      const uint32_t previous = (static_cast<uint32_t>(frame) + m_framesInFlight - 1) % m_framesInFlight;

      m_boundInput[frame] = previous;

      return std::array<vk::WriteDescriptorSet, 6> {
        vk::WriteDescriptorSet {
          .dstSet = set,
          .dstBinding = 0,
          .dstArrayElement = 0,
          .descriptorCount = 1,
          .descriptorType = vk::DescriptorType::eUniformBuffer,
          .pBufferInfo = &m_paramsBufferInfos[frame]
        },
        storageBufferWrite(set, 1, m_particleBufferInfos[previous]),
        storageBufferWrite(set, 2, m_particleBufferInfos[frame]),
        storageBufferWrite(set, 3, m_counterBufferInfos[frame]),
        storageBufferWrite(set, 4, m_indexBufferInfos[frame]),
        storageBufferWrite(set, 6, m_sortBufferInfos[frame])
      };
    });
  }

  void ParticleSystem::requireCapacitySupported(const uint32_t capacity) const
  {
    const vk::PhysicalDeviceLimits limits = m_logicalDevice->getPhysicalDevice()->getDeviceProperties().limits;

    const std::string problem = findParticleCapacityProblem(capacity, {
      .maxStorageBufferRange = limits.maxStorageBufferRange,
      .maxComputeWorkGroupCountX = limits.maxComputeWorkGroupCount[0],
      .maxMemoryAllocationSize = m_logicalDevice->getPhysicalDevice()->getMaxMemoryAllocationSize(),
      .framesInFlight = m_framesInFlight
    });

    if (!problem.empty())
    {
      throw std::invalid_argument(problem);
    }
  }

  void ParticleSystem::retireBuffers()
  {
    // Compute writes these buffers and the draw reads them, so frames in flight may still use them.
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
