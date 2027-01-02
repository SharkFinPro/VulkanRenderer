#include "Model.h"
#include "ModelLodCache.h"
#include "SkinGeometry.h"
#include "components/assets/cache/DerivedDataCache.h"
#include "components/commandBuffer/CommandBuffer.h"
#include "components/logicalDevice/DeviceMemoryAllocator.h"
#include "components/logicalDevice/LogicalDevice.h"
#include "components/logicalDevice/MemorySuballocator.h"
#include "components/physicalDevice/PhysicalDevice.h"
#include "components/uploadQueue/UploadQueue.h"
#include "utilities/Buffers.h"
#include "utilities/JobPool.h"
#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <utility>

namespace vke {

  namespace {

    // About what a compacted acceleration structure takes for a triangle, before one was built
    constexpr uint64_t s_blasTriangleBytes = 48;

    std::atomic<uint64_t> s_bufferReplacements { 0 };

    std::atomic<uint64_t> s_levelCountChanges { 0 };

  } // namespace

  Model::Model(const std::shared_ptr<LogicalDevice>& logicalDevice,
               const vk::CommandPool& commandPool,
               const char* path,
               const glm::vec3 rotation,
               const ModelLevelsNeeded& needed)
    : Model(logicalDevice, commandPool, readModelFile(path, glm::quat(glm::radians(rotation))), needed)
  {}

  Model::Model(const std::shared_ptr<LogicalDevice>& logicalDevice,
               const vk::CommandPool& commandPool,
               const char* path,
               const glm::quat orientation,
               const ModelLevelsNeeded& needed)
    : Model(logicalDevice, commandPool, readModelFile(path, glm::normalize(orientation)), needed)
  {}

  Model::Model(const std::shared_ptr<LogicalDevice>& logicalDevice,
               const vk::CommandPool& commandPool,
               ModelFile file,
               const ModelLevelsNeeded& needed)
    : DeviceObject(logicalDevice, ResourceKind::model)
  {
    m_source.geometry = std::move(file.geometry);
    m_source.path = std::move(file.path);
    m_source.orientation = file.orientation;
    m_source.rigBone = file.rigBone;
    m_doubleSided = file.doubleSided;
    m_alphaCutoff = file.alphaCutoff;
    m_bounds = file.bounds;
    m_uvDensitySquared = file.uvDensitySquared;

    createBuffers(commandPool, needed);
  }

  Model::Model(const std::shared_ptr<LogicalDevice>& logicalDevice,
               const vk::CommandPool& commandPool,
               const std::span<const Vertex> vertices,
               const std::span<const uint32_t> indices,
               const ModelLevelsNeeded& needed)
    : DeviceObject(logicalDevice, ResourceKind::model)
  {
    requireTriangles(vertices, indices, "Model");

    m_source.geometry = std::make_shared<const ModelGeometry>(ModelGeometry {
      .vertices = { vertices.begin(), vertices.end() },
      .indices = { indices.begin(), indices.end() }
    });

    measureGeometry();

    createBuffers(commandPool, needed);
  }

  Model::Model(const std::shared_ptr<LogicalDevice>& logicalDevice,
               std::shared_ptr<const SkinGeometry> skin)
    : DeviceObject(logicalDevice, ResourceKind::model),
      m_skin(std::move(skin))
  {
    const RigSkin& file = m_skin->getSkin();
    m_source.geometry = file.geometry;
    m_keepsSource = true;
    m_doubleSided = file.doubleSided;
    m_alphaCutoff = file.alphaCutoff;
    m_bounds = file.bounds;
    m_uvDensitySquared = file.uvDensitySquared;

    const bool rayTracing = m_skin->getIndexAddress() != 0;

    ModelBuffers buffers;
    buffers.vertexCount = m_skin->getVertexCount();

    Buffers::createBuffer(
      m_logicalDevice,
      buffers.vertexCount * sizeof(Vertex),
      vk::BufferUsageFlagBits::eVertexBuffer | vk::BufferUsageFlagBits::eStorageBuffer |
      vk::BufferUsageFlagBits::eShaderDeviceAddress |
      (rayTracing ? vk::BufferUsageFlagBits::eAccelerationStructureBuildInputReadOnlyKHR : vk::BufferUsageFlagBits {}),
      vk::MemoryPropertyFlagBits::eDeviceLocal,
      buffers.vertices,
      buffers.vertexMemory
    );

    buffers.vertexAddress = m_logicalDevice->getBufferDeviceAddress(*buffers.vertices);

    if (rayTracing)
    {
      buffers.blas = createRefitBlas(m_logicalDevice, m_skin->getBlasSizes(0));
    }

    setLevels({ m_skin->getLevels().begin(), m_skin->getLevels().end() });
    show(std::move(buffers), 0);
    setPosedLevel(0);
  }

  void Model::setPosedLevel(const uint32_t level)
  {
    const ModelLevel& shown = m_levels[level];
    const vk::DeviceAddress indices = m_skin->getIndexAddress();

    m_finestLevel = level;
    m_buffers.vertexCount = shown.vertexCount;
    m_buffers.indexCount = shown.indexCount;
    m_buffers.indexAddress = indices == 0 ? 0 : indices + m_firstIndices[level] * sizeof(uint32_t);
  }

  Model::~Model()
  {
    if (!m_logicalDevice)
    {
      return;
    }

    m_logicalDevice->addGeometryBytes(-static_cast<int64_t>(m_countedResidentBytes),
                                      -static_cast<int64_t>(m_countedFullBytes));

    // The frame being recorded and those in flight may copy into what is not shown yet
    dropChange();
    dropLods();

    if (m_streamed)
    {
      m_logicalDevice->retireHandles(std::exchange(m_buffers, {}));
    }
  }

  void Model::destroyVulkanObjects()
  {
    m_logicalDevice->addGeometryBytes(-static_cast<int64_t>(m_countedResidentBytes),
                                      -static_cast<int64_t>(m_countedFullBytes));

    m_lodUpload.reset();
    m_change.reset();

    // Moved out, so its members are destroyed in reverse order of declaration
    const ModelBuffers destroyed = std::exchange(m_buffers, {});
  }

  void Model::measureGeometry()
  {
    const ModelMeasures measures = measureModelGeometry(*m_source.geometry);

    m_bounds = measures.bounds;
    m_uvDensitySquared = measures.uvDensitySquared;
  }

  void Model::createBuffers(const vk::CommandPool commandPool,
                            const ModelLevelsNeeded& needed)
  {
    m_source.cache = needed.cache;
    m_keepsSource = needed.keepsGeometry;

    if (createCoarserBuffers(commandPool, needed))
    {
      return;
    }

    const ModelGeometry& geometry = *m_source.geometry;
    const auto indexCount = static_cast<uint32_t>(geometry.indices.size());

    setLevels({ { .vertexCount = static_cast<uint32_t>(geometry.vertices.size()), .indexCount = indexCount } });
    show(uploadModel(m_logicalDevice, commandPool,
                     { .vertices = geometry.vertices, .indices = geometry.indices, .indexCount = indexCount },
                     MemoryRecovery::reclaim), 0);
  }

  bool Model::createCoarserBuffers(const vk::CommandPool commandPool,
                                   const ModelLevelsNeeded& needed)
  {
    const ModelGeometry& geometry = *m_source.geometry;
    const auto indexCount = static_cast<uint32_t>(geometry.indices.size());
    const ModelLevel whole { .vertexCount = static_cast<uint32_t>(geometry.vertices.size()), .indexCount = indexCount };

    if (indexCount / 3 < s_minModelLodTriangles || (needed.finest == 0 && fits({ &whole, 1 }, 0, needed)))
    {
      return false;
    }

    MadeLevels made = makeLevels(m_source, {});
    const uint32_t finest = chooseLevel(made.levels, needed);

    if (finest == 0)
    {
      return false;
    }

    const PackedModel packed = packModel(geometry.vertices, geometry.indices, made.lods, finest);

    setLevels(made.levels);
    show(uploadModel(m_logicalDevice, commandPool, viewOf(packed), MemoryRecovery::reclaim), finest);

    m_lodUpload = std::make_shared<UploadState>(UploadState { .ready = true });
    settleSource(made);

    return true;
  }

  uint32_t Model::chooseLevel(const std::span<const ModelLevel> levels,
                              const ModelLevelsNeeded& needed) const
  {
    const uint32_t floor = floorLevel(levels);
    uint32_t finest = std::min(needed.finest, floor);

    while (finest < floor && !fits(levels, finest, needed))
    {
      ++finest;
    }

    return finest;
  }

  bool Model::fits(const std::span<const ModelLevel> levels,
                   const uint32_t finest,
                   const ModelLevelsNeeded& needed) const
  {
    const uint32_t triangles = levels[finest].indexCount / 3;
    const uint64_t bytes = packedBytes(levels, finest);
    const BlasBuildBytes build = getBlasBuildBytes(*m_logicalDevice, levels.front().vertexCount, triangles);
    const uint64_t blasBytes = build.storage > 0 ? triangles * s_blasTriangleBytes : 0;

    return bytes + blasBytes <= needed.maxBytes &&
           bytes + build.storage + std::max(build.scratch, blasBytes) <= needed.maxPeakBytes;
  }

  ModelGeometryView Model::viewOf(const PackedModel& packed) const
  {
    return {
      .vertices = packed.vertices,
      .indices = packed.indices,
      .firstIndex = firstPackedIndex(m_levels, packed.finest),
      .indexCount = m_levels[packed.finest].indexCount
    };
  }

  bool Model::hasLevels() const
  {
    return m_lodUpload != nullptr;
  }

  void Model::setLevels(std::vector<ModelLevel> levels)
  {
    m_levels = std::move(levels);
    m_lodErrorsSquared.clear();

    for (const ModelLevel& level : std::span(m_levels).subspan(1))
    {
      m_lodErrorsSquared.push_back(level.error * level.error);
    }
  }

  void Model::show(ModelBuffers buffers,
                   const uint32_t finest)
  {
    m_buffers = std::move(buffers);
    s_bufferReplacements.fetch_add(1, std::memory_order_relaxed);
    m_finestLevel = finest;
    m_firstIndices.resize(m_levels.size());

    for (uint32_t level = 0; level < m_levels.size(); ++level)
    {
      m_firstIndices[level] = m_levels.size() > 1 ? firstPackedIndex(m_levels, level) : 0;
    }

    updateResidentBytes();
  }

  vk::AccelerationStructureGeometryTrianglesDataKHR Model::getTriangles() const
  {
    return m_buffers.getTriangles();
  }

  void Model::draw(const std::shared_ptr<CommandBuffer>& commandBuffer,
                   const uint32_t firstInstance,
                   const uint32_t instanceCount,
                   const uint32_t level) const
  {
    const uint32_t drawn = drawnLevel(level, m_finestLevel);
    const bool apart = drawn > m_finestLevel && *m_buffers.lodIndices;

    constexpr vk::DeviceSize offsets = 0;
    commandBuffer->bindVertexBuffers(0, { m_buffers.vertices }, offsets);

    if (m_skin)
    {
      commandBuffer->bindIndexBuffer(m_skin->getIndices(), 0, vk::IndexType::eUint32);
    }
    else
    {
      commandBuffer->bindIndexBuffer(apart ? *m_buffers.lodIndices : *m_buffers.indices, 0, vk::IndexType::eUint32);
    }

    commandBuffer->drawIndexed(m_levels[drawn].indexCount, instanceCount, m_firstIndices[drawn], 0, firstInstance);
  }

  const std::shared_ptr<const ModelGeometry>& Model::getGeometry() const
  {
    if (m_keepsSource.load(std::memory_order_acquire))
    {
      return m_source.geometry;
    }

    const std::lock_guard loadLock(m_loadMutex);

    std::shared_ptr<const ModelGeometry> geometry = loadGeometry(getSource());

    const std::lock_guard lock(m_sourceMutex);

    // Another caller may have been first
    if (!m_keepsSource.load(std::memory_order_relaxed))
    {
      m_source.geometry = std::move(geometry);
      m_keepsSource.store(true, std::memory_order_release);
    }

    return m_source.geometry;
  }

  ModelSource Model::getSource() const
  {
    const std::lock_guard lock(m_sourceMutex);

    return m_source;
  }

  uint32_t Model::getLodCount() const
  {
    return static_cast<uint32_t>(getLodErrorsSquared().size());
  }

  std::span<const float> Model::getLodErrorsSquared() const
  {
    return m_lodUpload && m_lodUpload->ready ? std::span<const float>(m_lodErrorsSquared) : std::span<const float>();
  }

  float Model::getLodError(const uint32_t level) const
  {
    return m_levels[level].error;
  }

  uint32_t Model::getFinestResidentLevel() const
  {
    return m_finestLevel;
  }

  ResidentLevelsStatus Model::getResidentLevelsStatus() const
  {
    return m_residentLevelsStatus;
  }

  uint32_t Model::getTriangleCount() const
  {
    return m_levels.front().indexCount / 3;
  }

  uint64_t Model::getResidentBytes() const
  {
    return m_buffers.byteCount();
  }

  GeometryDemand& Model::getDemand()
  {
    return m_demand;
  }

  bool Model::uploadLods(const MadeLevels& made,
                         const size_t first,
                         const size_t count,
                         UploadQueue& uploadQueue)
  {
    requireActive("Model::uploadLods");

    try
    {
      if (first == 0)
      {
        createLodBuffer(made);
      }

      enqueueLodIndices(made.lods, first, count, uploadQueue);
    }
    catch (const vk::SystemError& error)
    {
      if (!isOutOfMemory(error))
      {
        throw;
      }

      // The model draws whole, as it did
      dropLods();
      updateResidentBytes();

      return false;
    }

    return true;
  }

  void Model::createLodBuffer(const MadeLevels& made)
  {
    const vk::DeviceSize size = made.lods.indices.size() * sizeof(uint32_t);

    // Set first, so that dropLods clears what a failure leaves
    m_lodUpload = std::make_shared<UploadState>(UploadState { .readyCounter = &s_levelCountChanges });

    Buffers::createBuffer(
      m_logicalDevice,
      size,
      vk::BufferUsageFlagBits::eTransferDst | vk::BufferUsageFlagBits::eIndexBuffer,
      vk::MemoryPropertyFlagBits::eDeviceLocal,
      m_buffers.lodIndices,
      m_buffers.lodMemory,
      MemoryRecovery::none,
      streamedMemoryGroup(size)
    );

    setLevels(made.levels);

    m_firstIndices = { 0 };

    for (const ModelLod& lod : made.lods.levels)
    {
      m_firstIndices.push_back(lod.firstIndex);
    }

    updateResidentBytes();
  }

  void Model::enqueueLodIndices(const ModelLods& lods,
                                const size_t first,
                                const size_t count,
                                UploadQueue& uploadQueue) const
  {
    const vk::DeviceSize size = count * sizeof(uint32_t);
    UploadRequest request = uploadQueue.createRequest(m_lodUpload, size, MemoryRecovery::none);

    request.write(0, lods.indices.data() + first, size);
    request.copies.push_back({
      .destination = *m_buffers.lodIndices,
      .destinationOffset = first * sizeof(uint32_t),
      .size = size
    });
    request.completes = first + count == lods.indices.size();

    uploadQueue.enqueue(std::move(request));
  }

  void Model::dropLods()
  {
    if (!m_lodUpload)
    {
      return;
    }

    struct LodBuffer {
      PooledMemory memory;
      vk::raii::Buffer buffer = nullptr;
    };

    // The queue drops the requests of an owner that is gone
    m_lodUpload.reset();
    m_logicalDevice->retireHandles(LodBuffer { .memory = std::move(m_buffers.lodMemory),
                                               .buffer = std::move(m_buffers.lodIndices) });
    m_buffers.lodIndices = nullptr;
    m_levels.resize(1);
    m_lodErrorsSquared.clear();
    s_levelCountChanges.fetch_add(1, std::memory_order_relaxed);
  }

  void Model::settleSource(MadeLevels& made)
  {
    m_levelsSettled = true;

    const std::lock_guard lock(m_sourceMutex);

    m_sourceHold = vke::settleSource(m_source, made);
  }

  ReleasedSource Model::releaseSource()
  {
    const std::lock_guard lock(m_sourceMutex);

    ReleasedSource released = vke::releaseSource(m_source, m_sourceHold, m_keepsSource.load(std::memory_order_relaxed));

    m_sourceHold = {};

    return released;
  }

  bool Model::beginChange(const PackedModel& packed)
  {
    try
    {
      Change change;
      change.buffers = createModelBuffers(m_logicalDevice, viewOf(packed), MemoryRecovery::none);

      if (change.buffers.vertexAddress != 0)
      {
        change.build = std::make_shared<UploadBlasBuild>(createModelBlas(m_logicalDevice, change.buffers,
                                                                         MemoryRecovery::none));
        change.scratchBytes = change.build->scratchMemory.getSize();
        change.compactedSizeQuery = createCompactedSizeQuery(*m_logicalDevice);
        change.build->compactedSizeQuery = *change.compactedSizeQuery;
      }

      change.finest = packed.finest;
      change.upload = std::make_shared<UploadState>();

      m_change = std::move(change);
    }
    catch (const vk::SystemError& error)
    {
      if (!isOutOfMemory(error))
      {
        throw;
      }

      return false;
    }

    return true;
  }

  uint64_t Model::getChangeBytesLeft(const PackedModel& packed) const
  {
    return viewOf(packed).byteCount() - (m_change ? m_change->uploadedBytes : 0);
  }

  uint64_t Model::getChangeBytes() const
  {
    return m_change ? m_change->buffers.byteCount() + m_change->compacted.memory.getSize() + m_change->scratchBytes : 0;
  }

  bool Model::uploadChange(const PackedModel& packed,
                           const uint64_t allowedBytes,
                           UploadQueue& uploadQueue)
  {
    try
    {
      enqueueChange(packed, std::min(allowedBytes / sizeof(uint32_t) * sizeof(uint32_t), getChangeBytesLeft(packed)),
                    uploadQueue);
    }
    catch (const vk::SystemError& error)
    {
      if (!isOutOfMemory(error))
      {
        throw;
      }

      dropChange();

      return false;
    }

    return true;
  }

  void Model::enqueueChange(const PackedModel& packed,
                            const uint64_t bytes,
                            UploadQueue& uploadQueue)
  {
    const uint64_t vertexBytes = packed.vertices.size() * sizeof(Vertex);
    const uint64_t begin = m_change->uploadedBytes;
    const uint64_t end = begin + bytes;

    UploadRequest request = uploadQueue.createRequest(m_change->upload, bytes, MemoryRecovery::none);

    // Copies what the part has of data, which starts at first in the whole
    const auto copy = [&](const void* data, const vk::Buffer buffer, const uint64_t first, const uint64_t size) {
      const uint64_t from = std::max(begin, first);
      const uint64_t to = std::min(end, first + size);

      if (from < to)
      {
        request.write(from - begin, static_cast<const std::byte*>(data) + (from - first), to - from);
        request.copies.push_back({
          .destination = buffer,
          .sourceOffset = from - begin,
          .destinationOffset = from - first,
          .size = to - from
        });
      }
    };

    copy(packed.vertices.data(), *m_change->buffers.vertices, 0, vertexBytes);
    copy(packed.indices.data(), *m_change->buffers.indices, vertexBytes, packed.indices.size() * sizeof(uint32_t));

    request.completes = bytes == getChangeBytesLeft(packed);

    if (request.completes && m_change->build)
    {
      request.blas = std::move(*m_change->build);
      m_change->build.reset();
    }

    uploadQueue.enqueue(std::move(request));
    m_change->uploadedBytes = end;
  }

  bool Model::isChangeReady(UploadQueue& uploadQueue)
  {
    if (!m_change->upload->ready)
    {
      return false;
    }

    // Retired with the commands that used it
    m_change->scratchBytes = 0;

    if (m_change->stage == Change::Stage::uploading && *m_change->buffers.blas.handle)
    {
      // The commands that begin the query are not submitted before the next frame
      m_change->stage = Change::Stage::measuring;

      return false;
    }

    return m_change->stage != Change::Stage::measuring || compactChange(uploadQueue);
  }

  bool Model::compactChange(UploadQueue& uploadQueue)
  {
    const vk::DeviceSize size = readCompactedSize(*m_logicalDevice, *m_change->compactedSizeQuery);

    if (size == 0)
    {
      return false;
    }

    std::optional<ModelBlas> compacted = createCompactedBlas(m_logicalDevice, m_change->buffers.blas, size);

    if (!compacted)
    {
      return true;
    }

    m_change->compacted = std::move(*compacted);
    m_change->upload = std::make_shared<UploadState>();
    m_change->stage = Change::Stage::compacting;

    UploadRequest request = uploadQueue.createRequest(m_change->upload, 0);
    request.compaction = { .source = *m_change->buffers.blas.handle, .destination = *m_change->compacted.handle };
    uploadQueue.enqueue(std::move(request));

    return false;
  }

  void Model::finishChange()
  {
    if (m_change->stage == Change::Stage::compacting)
    {
      std::swap(m_change->buffers.blas, m_change->compacted);
    }

    m_logicalDevice->retireHandles(std::exchange(m_buffers, {}));
    show(std::move(m_change->buffers), m_change->finest);
    m_streamed = true;

    // What is left of it is what was compacted
    dropChange();
  }

  void Model::dropChange()
  {
    if (m_change)
    {
      m_logicalDevice->retireHandles(std::move(*m_change));
      m_change.reset();
    }
  }

  bool Model::changeNow(const PackedModel& packed,
                        const vk::CommandPool commandPool)
  {
    try
    {
      ModelBuffers buffers = uploadModel(m_logicalDevice, commandPool, viewOf(packed), MemoryRecovery::none);

      m_logicalDevice->retireHandles(std::exchange(m_buffers, {}));
      show(std::move(buffers), packed.finest);
    }
    catch (const vk::SystemError& error)
    {
      if (!isOutOfMemory(error))
      {
        throw;
      }

      return false;
    }

    return true;
  }

  uint64_t Model::estimateBytes(const uint32_t finest) const
  {
    const uint64_t blasBytes = m_buffers.blas.memory.getSize() * m_levels[finest].indexCount /
                               m_levels[m_finestLevel].indexCount;

    return packedBytes(m_levels, finest) + blasBytes;
  }

  void Model::updateResidentBytes()
  {
    const uint64_t resident = m_buffers.byteCount();
    const uint64_t full = m_finestLevel == 0 ? resident : estimateBytes(0);

    m_logicalDevice->addGeometryBytes(static_cast<int64_t>(resident) - static_cast<int64_t>(m_countedResidentBytes),
                                      static_cast<int64_t>(full) - static_cast<int64_t>(m_countedFullBytes));

    m_countedResidentBytes = resident;
    m_countedFullBytes = full;
  }

  uint64_t Model::getBufferReplacements()
  {
    return s_bufferReplacements.load(std::memory_order_relaxed);
  }

  uint64_t Model::getLevelCountChanges()
  {
    return s_levelCountChanges.load(std::memory_order_relaxed);
  }

  vk::AccelerationStructureKHR Model::getBLAS() const
  {
    return *m_buffers.blas.handle;
  }

  vk::DeviceAddress Model::getBLASAddress() const
  {
    return m_buffers.blas.address;
  }

  uint32_t Model::getTracedTriangleCount() const
  {
    return m_buffers.indexCount / 3;
  }

  vk::DeviceAddress Model::getVertexBufferAddress() const
  {
    return m_buffers.vertexAddress;
  }

  vk::DeviceAddress Model::getIndexBufferAddress() const
  {
    return m_buffers.indexAddress;
  }

  const std::vector<Vertex>& Model::getVertices() const
  {
    return getGeometry()->vertices;
  }

  const std::vector<uint32_t>& Model::getIndices() const
  {
    return getGeometry()->indices;
  }

  bool Model::isDoubleSided() const
  {
    return m_doubleSided;
  }

  float Model::getAlphaCutoff() const
  {
    return m_alphaCutoff;
  }

  const AABB& Model::getBounds() const
  {
    return m_bounds;
  }

  bool Model::isSkinned() const
  {
    return m_skin != nullptr;
  }

  bool Model::hasSkinMotion() const
  {
    return m_skinMotion;
  }

  bool Model::setSkinMotion(const bool moved)
  {
    return std::exchange(m_skinMotion, moved) != moved;
  }

  void Model::setBounds(const AABB& bounds)
  {
    m_bounds = bounds;
  }

  float Model::getUvDensitySquared() const
  {
    return m_uvDensitySquared;
  }
} // namespace vke