#include "SkinnedGeometry.h"
#include "Mesh.h"
#include "Model.h"
#include "../../commandBuffer/SingleUseCommandBuffer.h"
#include "../../logicalDevice/LogicalDevice.h"
#include "../../pipelines/implementations/DeltaMushPipeline.h"
#include "../../pipelines/implementations/SkinningPipeline.h"
#include "../../pipelines/implementations/SmoothNormalsPipeline.h"
#include "../../../utilities/Buffers.h"
#include <cmath>
#include <cstring>
#include <unordered_map>

namespace {

  // Vertex -> the vertex it *is*, as a dense index, welding by position.
  //
  // A texture seam gives one point on a surface several vertices. Every pass
  // reasoning about *neighbourhoods* has to treat them as one: a Laplacian over
  // index adjacency would see two one-sided surfaces meeting at nothing and
  // smooth them apart.
  //
  // Quantised rather than compared exactly -- two copies of a point are only
  // bit-identical if whatever wrote them was careful.
  uint32_t buildWeldedIndices(const std::vector<vke::Vertex>& vertices,
                              std::vector<uint32_t>& welded)
  {
    struct Key {
      int64_t x, y, z;

      bool operator==(const Key& other) const
      {
        return x == other.x && y == other.y && z == other.z;
      }
    };

    struct Hash {
      size_t operator()(const Key& key) const
      {
        // Three odd primes, which is the usual cheap spatial hash and is plenty
        // for a table this size.
        return static_cast<size_t>(key.x * 73856093 ^ key.y * 19349663 ^ key.z * 83492791);
      }
    };

    std::unordered_map<Key, uint32_t, Hash> seen;
    seen.reserve(vertices.size());

    welded.resize(vertices.size());

    uint32_t next = 0;

    for (size_t i = 0; i < vertices.size(); i++)
    {
      const Key key {
        static_cast<int64_t>(std::llround(vertices[i].pos.x * 100000.0f)),
        static_cast<int64_t>(std::llround(vertices[i].pos.y * 100000.0f)),
        static_cast<int64_t>(std::llround(vertices[i].pos.z * 100000.0f))
      };

      const auto [entry, inserted] = seen.try_emplace(key, next);

      welded[i] = entry->second;

      if (inserted)
      {
        next++;
      }
    }

    return next;
  }

  // Area-weighted vertex normals. The cross product is left unnormalised
  // deliberately: its length is twice the triangle's area, which is the
  // weighting a smooth normal wants.
  //
  // Accumulated per welded vertex, so copies either side of a texture seam get
  // the whole fan rather than half of one each.
  void accumulateSmoothNormals(const std::vector<vke::Vertex>& vertices,
                               const std::vector<uint32_t>& indices,
                               const std::vector<uint32_t>& welded,
                               const uint32_t weldedCount,
                               std::vector<glm::vec4>& normals)
  {
    std::vector<glm::vec3> totals(weldedCount, glm::vec3(0.0f));

    for (size_t i = 0; i + 2 < indices.size(); i += 3)
    {
      const uint32_t a = indices[i];
      const uint32_t b = indices[i + 1];
      const uint32_t c = indices[i + 2];

      const glm::vec3 face = glm::cross(vertices[b].pos - vertices[a].pos,
                                        vertices[c].pos - vertices[a].pos);

      totals[welded[a]] += face;
      totals[welded[b]] += face;
      totals[welded[c]] += face;
    }

    normals.resize(vertices.size());

    for (size_t i = 0; i < vertices.size(); i++)
    {
      const glm::vec3& total = totals[welded[i]];
      const float length = glm::length(total);

      // A degenerate fan leaves a zero, which the shader's transport turns into
      // the identity -- keeping what the asset authored rather than inventing a
      // direction.
      const glm::vec3 unit = length > 1e-12f ? total / length : vertices[i].normal;

      normals[i] = glm::vec4(unit, 0.0f);
    }
  }

  // Welded vertex -> incident triangles, as one contiguous run each. Counting
  // first and filling second avoids a vector per vertex.
  void buildAdjacency(const uint32_t weldedCount,
                      const std::vector<uint32_t>& indices,
                      const std::vector<uint32_t>& welded,
                      std::vector<uint32_t>& offsets,
                      std::vector<uint32_t>& adjacency)
  {
    offsets.assign(weldedCount + 1, 0);

    for (const uint32_t index : indices)
    {
      offsets[welded[index] + 1]++;
    }

    for (size_t i = 1; i < offsets.size(); i++)
    {
      offsets[i] += offsets[i - 1];
    }

    adjacency.assign(indices.size(), 0);

    std::vector<uint32_t> cursor(offsets.begin(), offsets.end() - 1);

    for (size_t i = 0; i + 2 < indices.size(); i += 3)
    {
      const auto triangle = static_cast<uint32_t>(i / 3);

      for (size_t corner = 0; corner < 3; corner++)
      {
        adjacency[cursor[welded[indices[i + corner]]]++] = triangle;
      }
    }
  }

  // Creates a device-local storage buffer and stages `data` into it once.
  template<typename T>
  void uploadStatic(const std::shared_ptr<vke::LogicalDevice>& logicalDevice,
                    const vk::CommandPool& commandPool,
                    const std::vector<T>& data,
                    const vk::BufferUsageFlags extraUsage,
                    vk::raii::Buffer& buffer,
                    vk::raii::DeviceMemory& memory)
  {
    const vk::DeviceSize size = sizeof(T) * data.size();

    vk::raii::Buffer staging = nullptr;
    vk::raii::DeviceMemory stagingMemory = nullptr;

    vke::Buffers::createBuffer(
      logicalDevice, size,
      vk::BufferUsageFlagBits::eTransferSrc,
      vk::MemoryPropertyFlagBits::eHostVisible | vk::MemoryPropertyFlagBits::eHostCoherent,
      staging, stagingMemory
    );

    vke::Buffers::doMappedMemoryOperation(stagingMemory, [&data, size](void* mapped) {
      std::memcpy(mapped, data.data(), size);
    });

    vke::Buffers::createBuffer(
      logicalDevice, size,
      vk::BufferUsageFlagBits::eStorageBuffer | vk::BufferUsageFlagBits::eTransferDst |
      vk::BufferUsageFlagBits::eShaderDeviceAddress | extraUsage,
      vk::MemoryPropertyFlagBits::eDeviceLocal,
      buffer, memory
    );

    vke::Buffers::copyBuffer(logicalDevice, commandPool, logicalDevice->getGraphicsQueue(),
                             *staging, *buffer, size);
  }

}

namespace vke {

  SkinnedGeometry::SkinnedGeometry(std::shared_ptr<LogicalDevice> logicalDevice,
                                   const vk::CommandPool& commandPool,
                                   std::shared_ptr<Model> model,
                                   const bool rayTracing)
    : m_logicalDevice(std::move(logicalDevice)), m_commandPool(commandPool),
      m_model(std::move(model)), m_rayTracing(rayTracing)
  {
    const auto& meshes = m_model->getMeshes();

    m_submeshes.reserve(meshes.size());

    for (const auto& mesh : meshes)
    {
      Submesh submesh;

      createSubmesh(submesh, *mesh);

      m_submeshes.push_back(std::move(submesh));
    }

    createPalette();
    createDescriptors();

    m_skinPipeline = std::make_unique<SkinningPipeline>(m_logicalDevice, *m_skinLayout);
    m_normalPipeline = std::make_unique<SmoothNormalsPipeline>(m_logicalDevice, *m_normalLayout);
    m_mushPipeline = std::make_unique<DeltaMushPipeline>(m_logicalDevice, *m_mushLayout);

    writeDescriptors();

    bakeDeltas();
  }

  // Out of line so the unique_ptr members can hold incomplete types in the header.
  SkinnedGeometry::~SkinnedGeometry() = default;

  void SkinnedGeometry::createSubmesh(Submesh& submesh, const Mesh& mesh)
  {
    const auto& vertices = mesh.getVertices();
    const auto& indices = mesh.getIndices();

    submesh.vertexCount = static_cast<uint32_t>(vertices.size());
    submesh.primitiveCount = static_cast<uint32_t>(indices.size() / 3);
    submesh.indexBuffer = mesh.getIndexBuffer();

    uploadStatic(m_logicalDevice, m_commandPool, vertices, {},
                 submesh.bindBuffer, submesh.bindBufferMemory);

    // Simultaneously the acceleration structure's build input, the raster path's
    // vertex buffer and the ray tracer's copy source. The build-input usage is
    // only legal where the extension is.
    vk::BufferUsageFlags posedUsage =
      vk::BufferUsageFlagBits::eStorageBuffer | vk::BufferUsageFlagBits::eVertexBuffer |
      vk::BufferUsageFlagBits::eTransferSrc | vk::BufferUsageFlagBits::eShaderDeviceAddress;

    if (m_rayTracing)
    {
      posedUsage |= vk::BufferUsageFlagBits::eAccelerationStructureBuildInputReadOnlyKHR;
    }

    Buffers::createBuffer(
      m_logicalDevice,
      sizeof(Vertex) * vertices.size(),
      posedUsage,
      vk::MemoryPropertyFlagBits::eDeviceLocal,
      submesh.vertexBuffer,
      submesh.vertexBufferMemory
    );

    std::vector<uint32_t> welded;
    const uint32_t weldedCount = buildWeldedIndices(vertices, welded);

    std::vector<glm::vec4> bindNormals;
    accumulateSmoothNormals(vertices, indices, welded, weldedCount, bindNormals);

    std::vector<uint32_t> offsets;
    std::vector<uint32_t> adjacency;
    buildAdjacency(weldedCount, indices, welded, offsets, adjacency);

    // Delta Mush's working set: two ping-pong buffers for the Laplacian passes
    // and the baked offsets. All device-local and never read back.
    const vk::DeviceSize smoothSize = sizeof(glm::vec4) * vertices.size();

    const auto createWorkingBuffer = [this, smoothSize](vk::raii::Buffer& buffer,
                                                        vk::raii::DeviceMemory& memory) {
      Buffers::createBuffer(
        m_logicalDevice, smoothSize,
        vk::BufferUsageFlagBits::eStorageBuffer | vk::BufferUsageFlagBits::eShaderDeviceAddress,
        vk::MemoryPropertyFlagBits::eDeviceLocal,
        buffer, memory
      );
    };

    createWorkingBuffer(submesh.smoothBufferA, submesh.smoothMemoryA);
    createWorkingBuffer(submesh.smoothBufferB, submesh.smoothMemoryB);
    createWorkingBuffer(submesh.deltaBuffer, submesh.deltaMemory);
    createWorkingBuffer(submesh.bindSmoothBuffer, submesh.bindSmoothMemory);

    uploadStatic(m_logicalDevice, m_commandPool, bindNormals, {},
                 submesh.bindNormalBuffer, submesh.bindNormalMemory);
    uploadStatic(m_logicalDevice, m_commandPool, offsets, {},
                 submesh.adjacencyOffsetBuffer, submesh.adjacencyOffsetMemory);
    uploadStatic(m_logicalDevice, m_commandPool, adjacency, {},
                 submesh.adjacencyBuffer, submesh.adjacencyMemory);
    uploadStatic(m_logicalDevice, m_commandPool, indices, {},
                 submesh.indexStorageBuffer, submesh.indexStorageMemory);
    uploadStatic(m_logicalDevice, m_commandPool, welded, {},
                 submesh.weldedIndexBuffer, submesh.weldedIndexMemory);

    // Acceleration structures are ray tracing's alone. The posed buffer above
    // exists either way, because the raster path draws from it.
    if (!m_rayTracing)
    {
      return;
    }

    // The structure is built from the posed buffer, which compute has not filled
    // yet. That is fine: update() runs a full build the first time round, and
    // nothing traces this object before then.
    vk::AccelerationStructureGeometryTrianglesDataKHR trianglesData{};
    vk::AccelerationStructureGeometryKHR geometry{};
    vk::AccelerationStructureBuildGeometryInfoKHR buildGeometryInfo{};

    describeGeometry(submesh, trianglesData, geometry, buildGeometryInfo);

    vk::AccelerationStructureBuildSizesInfoKHR buildSizesInfo{};

    m_logicalDevice->getAccelerationStructureBuildSizes(buildGeometryInfo, submesh.primitiveCount,
                                                        buildSizesInfo);

    Buffers::createBuffer(
      m_logicalDevice,
      buildSizesInfo.accelerationStructureSize,
      vk::BufferUsageFlagBits::eAccelerationStructureStorageKHR | vk::BufferUsageFlagBits::eShaderDeviceAddress,
      vk::MemoryPropertyFlagBits::eDeviceLocal,
      submesh.blasBuffer,
      submesh.blasBufferMemory
    );

    const vk::AccelerationStructureCreateInfoKHR accelerationStructureCreateInfo {
      .buffer = *submesh.blasBuffer,
      .size = buildSizesInfo.accelerationStructureSize,
      .type = vk::AccelerationStructureTypeKHR::eBottomLevel
    };

    submesh.blas = m_logicalDevice->createAccelerationStructure(accelerationStructureCreateInfo);

    // Kept for the lifetime of the object rather than allocated per frame: this
    // runs every frame, and the refit needs the smaller of the two sizes.
    Buffers::createBuffer(
      m_logicalDevice,
      std::max(buildSizesInfo.buildScratchSize, buildSizesInfo.updateScratchSize),
      vk::BufferUsageFlagBits::eStorageBuffer | vk::BufferUsageFlagBits::eShaderDeviceAddress,
      vk::MemoryPropertyFlagBits::eDeviceLocal,
      submesh.scratchBuffer,
      submesh.scratchBufferMemory
    );
  }

  void SkinnedGeometry::createPalette()
  {
    Buffers::createBuffer(
      m_logicalDevice,
      sizeof(DualQuaternion) * MAX_BONES,
      vk::BufferUsageFlagBits::eStorageBuffer,
      vk::MemoryPropertyFlagBits::eHostVisible | vk::MemoryPropertyFlagBits::eHostCoherent,
      m_paletteBuffer,
      m_paletteBufferMemory
    );
  }

  void SkinnedGeometry::createDescriptors()
  {
    const auto submeshes = static_cast<uint32_t>(m_submeshes.size());

    const auto skinBindings = SkinningPipeline::layoutBindings();
    const auto normalBindings = SmoothNormalsPipeline::layoutBindings();
    const auto mushBindings = DeltaMushPipeline::layoutBindings();

    m_skinLayout = m_logicalDevice->createDescriptorSetLayout({
      .bindingCount = static_cast<uint32_t>(skinBindings.size()),
      .pBindings = skinBindings.data()
    });

    m_normalLayout = m_logicalDevice->createDescriptorSetLayout({
      .bindingCount = static_cast<uint32_t>(normalBindings.size()),
      .pBindings = normalBindings.data()
    });

    m_mushLayout = m_logicalDevice->createDescriptorSetLayout({
      .bindingCount = static_cast<uint32_t>(mushBindings.size()),
      .pBindings = mushBindings.data()
    });

    // Two Delta Mush sets per submesh -- the ping-pong is a pair of sets over
    // the same buffers, not a pair of buffers rebound per pass.
    const uint32_t buffers = submeshes *
      static_cast<uint32_t>(skinBindings.size() + normalBindings.size() +
                            mushBindings.size() * 2);

    const vk::DescriptorPoolSize poolSize {
      .type = vk::DescriptorType::eStorageBuffer,
      .descriptorCount = buffers
    };

    m_descriptorPool = m_logicalDevice->createDescriptorPool({
      .maxSets = submeshes * 4,
      .poolSizeCount = 1,
      .pPoolSizes = &poolSize
    });
  }

  void SkinnedGeometry::writeDescriptors()
  {
    // One set per submesh per pass, allocated once. The buffers they name never
    // change -- only their contents do -- so there is nothing to rewrite per
    // frame and nothing to double-buffer.
    for (auto& submesh : m_submeshes)
    {
      const std::array layouts { *m_skinLayout, *m_normalLayout, *m_mushLayout, *m_mushLayout };

      auto sets = m_logicalDevice->allocateDescriptorSets({
        .descriptorPool = *m_descriptorPool,
        .descriptorSetCount = static_cast<uint32_t>(layouts.size()),
        .pSetLayouts = layouts.data()
      });

      submesh.skinSet = *sets[0];
      submesh.normalSet = *sets[1];
      submesh.mushSetAB = *sets[2];
      submesh.mushSetBA = *sets[3];

      // Released from RAII: the pool owns them and outlives them, and holding
      // vk::raii::DescriptorSet here would free them back to a pool created
      // without eFreeDescriptorSet.
      for (auto& set : sets)
      {
        set.release();
      }

      const vk::DescriptorBufferInfo bind { .buffer = *submesh.bindBuffer, .range = vk::WholeSize };
      const vk::DescriptorBufferInfo posed { .buffer = *submesh.vertexBuffer, .range = vk::WholeSize };
      const vk::DescriptorBufferInfo palette { .buffer = *m_paletteBuffer, .range = vk::WholeSize };
      const vk::DescriptorBufferInfo indices { .buffer = *submesh.indexStorageBuffer, .range = vk::WholeSize };
      const vk::DescriptorBufferInfo offsets { .buffer = *submesh.adjacencyOffsetBuffer, .range = vk::WholeSize };
      const vk::DescriptorBufferInfo adjacency { .buffer = *submesh.adjacencyBuffer, .range = vk::WholeSize };
      const vk::DescriptorBufferInfo bindNormals { .buffer = *submesh.bindNormalBuffer, .range = vk::WholeSize };
      const vk::DescriptorBufferInfo smoothA { .buffer = *submesh.smoothBufferA, .range = vk::WholeSize };
      const vk::DescriptorBufferInfo smoothB { .buffer = *submesh.smoothBufferB, .range = vk::WholeSize };
      const vk::DescriptorBufferInfo deltas { .buffer = *submesh.deltaBuffer, .range = vk::WholeSize };
      const vk::DescriptorBufferInfo weldedIndices { .buffer = *submesh.weldedIndexBuffer, .range = vk::WholeSize };
      const vk::DescriptorBufferInfo bindSmooth { .buffer = *submesh.bindSmoothBuffer, .range = vk::WholeSize };

      const auto write = [](const vk::DescriptorSet set, const uint32_t binding,
                            const vk::DescriptorBufferInfo& info) {
        return vk::WriteDescriptorSet {
          .dstSet = set,
          .dstBinding = binding,
          .descriptorCount = 1,
          .descriptorType = vk::DescriptorType::eStorageBuffer,
          .pBufferInfo = &info
        };
      };

      m_logicalDevice->updateDescriptorSets({
        write(submesh.skinSet, 0, bind),
        write(submesh.skinSet, 1, posed),
        write(submesh.skinSet, 2, palette),

        write(submesh.normalSet, 0, bind),
        write(submesh.normalSet, 1, posed),
        write(submesh.normalSet, 2, indices),
        write(submesh.normalSet, 3, offsets),
        write(submesh.normalSet, 4, adjacency),
        write(submesh.normalSet, 5, bindNormals),
        write(submesh.normalSet, 6, weldedIndices),

        // The two sets differ in bindings 0 and 1 alone: A reads and B writes,
        // or the other way about.
        write(submesh.mushSetAB, 0, smoothA),
        write(submesh.mushSetAB, 1, smoothB),
        write(submesh.mushSetAB, 2, indices),
        write(submesh.mushSetAB, 3, offsets),
        write(submesh.mushSetAB, 4, adjacency),
        write(submesh.mushSetAB, 5, deltas),
        write(submesh.mushSetAB, 6, posed),
        write(submesh.mushSetAB, 7, weldedIndices),
        write(submesh.mushSetAB, 8, bindSmooth),
        // The same palette the skinning pass reads: the apply stage carries each
        // vertex's offset by that vertex's own skinned rotation.
        write(submesh.mushSetAB, 9, palette),

        write(submesh.mushSetBA, 0, smoothB),
        write(submesh.mushSetBA, 1, smoothA),
        write(submesh.mushSetBA, 2, indices),
        write(submesh.mushSetBA, 3, offsets),
        write(submesh.mushSetBA, 4, adjacency),
        write(submesh.mushSetBA, 5, deltas),
        write(submesh.mushSetBA, 6, posed),
        write(submesh.mushSetBA, 7, weldedIndices),
        write(submesh.mushSetBA, 8, bindSmooth),
        write(submesh.mushSetBA, 9, palette)
      });
    }
  }

  namespace {

    // Every Delta Mush pass reads what the pass before it wrote, across the
    // whole buffer rather than per invocation, so they cannot overlap.
    constexpr vk::MemoryBarrier2 COMPUTE_TO_COMPUTE {
      .srcStageMask = vk::PipelineStageFlagBits2::eComputeShader,
      .srcAccessMask = vk::AccessFlagBits2::eShaderStorageWrite,
      .dstStageMask = vk::PipelineStageFlagBits2::eComputeShader,
      .dstAccessMask = vk::AccessFlagBits2::eShaderStorageRead |
                       vk::AccessFlagBits2::eShaderStorageWrite
    };

  }

  void SkinnedGeometry::recordSmoothing(const CommandBuffer& commandBuffer) const
  {
    const auto barrier = [&commandBuffer] {
      commandBuffer.pipelineBarrier({
        .memoryBarrierCount = 1,
        .pMemoryBarriers = &COMPUTE_TO_COMPUTE
      });
    };

    // Seeded through the BA set, whose target is A -- so the first smoothing
    // pass, which reads A, has something to read.
    for (const auto& submesh : m_submeshes)
    {
      m_mushPipeline->dispatch(commandBuffer, submesh.mushSetBA, submesh.vertexCount,
                               DeltaMushPipeline::Mode::seed);
    }

    barrier();

    for (uint32_t pass = 0; pass < m_mushPipeline->getIterations(); pass++)
    {
      // A to B on even passes, B back to A on odd ones. With an even count the
      // last write lands in A, which is what the bake and apply stages read.
      for (const auto& submesh : m_submeshes)
      {
        m_mushPipeline->dispatch(commandBuffer,
                                 pass % 2 == 0 ? submesh.mushSetAB : submesh.mushSetBA,
                                 submesh.vertexCount,
                                 DeltaMushPipeline::Mode::smooth);
      }

      barrier();
    }
  }

  void SkinnedGeometry::bakeDeltas()
  {
    // An identity palette, which is what a default-constructed DualQuaternion
    // already is. Posing through it leaves every vertex where the asset put it,
    // so the smoothed surface and the offsets recorded against it describe the
    // bind pose exactly.
    const std::vector<DualQuaternion> identity(MAX_BONES);

    Buffers::doMappedMemoryOperation(m_paletteBufferMemory, [&identity](void* data) {
      std::memcpy(data, identity.data(), sizeof(DualQuaternion) * identity.size());
    });

    const auto commandBuffer = SingleUseCommandBuffer(m_logicalDevice, m_commandPool,
                                                      m_logicalDevice->getGraphicsQueue());

    commandBuffer.record([this, &commandBuffer] {
      m_skinPipeline->bind(commandBuffer);

      for (const auto& submesh : m_submeshes)
      {
        m_skinPipeline->dispatch(commandBuffer, submesh.skinSet, submesh.vertexCount);
      }

      commandBuffer.pipelineBarrier({
        .memoryBarrierCount = 1,
        .pMemoryBarriers = &COMPUTE_TO_COMPUTE
      });

      m_mushPipeline->bind(commandBuffer);

      recordSmoothing(commandBuffer);

      for (const auto& submesh : m_submeshes)
      {
        m_mushPipeline->dispatch(commandBuffer, submesh.mushSetAB, submesh.vertexCount,
                                 DeltaMushPipeline::Mode::bake);
      }
    });
  }

  void SkinnedGeometry::update(const CommandBuffer& commandBuffer,
                               const std::vector<DualQuaternion>& palette)
  {
    if (palette.empty())
    {
      return;
    }

    const size_t count = std::min(palette.size(), static_cast<size_t>(MAX_BONES));

    Buffers::doMappedMemoryOperation(m_paletteBufferMemory, [&palette, count](void* data) {
      std::memcpy(data, palette.data(), sizeof(DualQuaternion) * count);
    });

    // Positions first, for every submesh. The normals pass reads a vertex's
    // *neighbours*, so no normal can be computed until every position exists.
    m_skinPipeline->bind(commandBuffer);

    for (const auto& submesh : m_submeshes)
    {
      m_skinPipeline->dispatch(commandBuffer, submesh.skinSet, submesh.vertexCount);
    }

    commandBuffer.pipelineBarrier({
      .memoryBarrierCount = 1,
      .pMemoryBarriers = &COMPUTE_TO_COMPUTE
    });

    // Delta Mush sits between the two, and has to: it filters the positions
    // skinning wrote, and the normals pass measures its rotation against the
    // positions Delta Mush leaves behind. Recomputing normals first would
    // describe a surface that is about to move.
    m_mushPipeline->bind(commandBuffer);

    recordSmoothing(commandBuffer);

    for (const auto& submesh : m_submeshes)
    {
      m_mushPipeline->dispatch(commandBuffer, submesh.mushSetAB, submesh.vertexCount,
                               DeltaMushPipeline::Mode::apply);
    }

    commandBuffer.pipelineBarrier({
      .memoryBarrierCount = 1,
      .pMemoryBarriers = &COMPUTE_TO_COMPUTE
    });

    m_normalPipeline->bind(commandBuffer);

    for (const auto& submesh : m_submeshes)
    {
      m_normalPipeline->dispatch(commandBuffer, submesh.normalSet, submesh.vertexCount);
    }

    // The acceleration structure build reads the same buffer compute just
    // wrote, the raster path binds it as a vertex buffer, and the ray tracer
    // copies out of it.
    const vk::MemoryBarrier2 computeToConsumers {
      .srcStageMask = vk::PipelineStageFlagBits2::eComputeShader,
      .srcAccessMask = vk::AccessFlagBits2::eShaderStorageWrite,
      .dstStageMask = vk::PipelineStageFlagBits2::eAccelerationStructureBuildKHR |
                      vk::PipelineStageFlagBits2::eTransfer |
                      vk::PipelineStageFlagBits2::eVertexAttributeInput,
      // eShaderRead, not eShaderStorageRead: an acceleration structure build
      // reads its vertex input under the plain shader-read access, and the
      // storage variant is only legal paired with an actual shader stage --
      // which this destination mask deliberately has none of.
      .dstAccessMask = vk::AccessFlagBits2::eShaderRead |
                       vk::AccessFlagBits2::eTransferRead |
                       vk::AccessFlagBits2::eVertexAttributeRead
    };

    commandBuffer.pipelineBarrier({
      .memoryBarrierCount = 1,
      .pMemoryBarriers = &computeToConsumers
    });

    if (!m_rayTracing)
    {
      return;
    }

    // The builds are independent -- separate structures, separate scratch --
    // so they need no barriers between them.
    for (const auto& submesh : m_submeshes)
    {
      vk::AccelerationStructureGeometryTrianglesDataKHR trianglesData{};
      vk::AccelerationStructureGeometryKHR geometry{};
      vk::AccelerationStructureBuildGeometryInfoKHR buildGeometryInfo{};

      describeGeometry(submesh, trianglesData, geometry, buildGeometryInfo);

      buildGeometryInfo.mode = m_built ? vk::BuildAccelerationStructureModeKHR::eUpdate
                                       : vk::BuildAccelerationStructureModeKHR::eBuild;
      buildGeometryInfo.srcAccelerationStructure = m_built ? *submesh.blas : nullptr;
      buildGeometryInfo.dstAccelerationStructure = *submesh.blas;
      buildGeometryInfo.scratchData.deviceAddress =
        m_logicalDevice->getBufferDeviceAddress(*submesh.scratchBuffer);

      const vk::AccelerationStructureBuildRangeInfoKHR buildRangeInfo {
        .primitiveCount = submesh.primitiveCount,
        .primitiveOffset = 0,
        .firstVertex = 0,
        .transformOffset = 0
      };

      commandBuffer.buildAccelerationStructure(buildGeometryInfo, &buildRangeInfo);
    }

    m_built = true;
  }

  void SkinnedGeometry::describeGeometry(const Submesh& submesh,
                                         vk::AccelerationStructureGeometryTrianglesDataKHR& trianglesData,
                                         vk::AccelerationStructureGeometryKHR& geometry,
                                         vk::AccelerationStructureBuildGeometryInfoKHR& buildGeometryInfo) const
  {
    trianglesData = {
      .vertexFormat = vk::Format::eR32G32B32Sfloat,
      .vertexData = m_logicalDevice->getBufferDeviceAddress(*submesh.vertexBuffer),
      .vertexStride = sizeof(Vertex),
      .maxVertex = submesh.vertexCount - 1,
      .indexType = vk::IndexType::eUint32,
      // Indices never move with the pose, so the mesh's own buffer is reused
      // rather than copied per object.
      .indexData = m_logicalDevice->getBufferDeviceAddress(submesh.indexBuffer)
    };

    geometry = {
      .geometryType = vk::GeometryTypeKHR::eTriangles,
      .geometry = trianglesData,
      .flags = vk::GeometryFlagBitsKHR::eOpaque
    };

    buildGeometryInfo = {
      .type = vk::AccelerationStructureTypeKHR::eBottomLevel,
      // eAllowUpdate has to be set on the *initial* build for any later refit to
      // be legal, so it is part of the description both paths share.
      .flags = vk::BuildAccelerationStructureFlagBitsKHR::ePreferFastTrace |
               vk::BuildAccelerationStructureFlagBitsKHR::eAllowUpdate,
      .geometryCount = 1,
      .pGeometries = &geometry
    };
  }

  vk::AccelerationStructureKHR SkinnedGeometry::getBLAS(const size_t meshIndex) const
  {
    return *m_submeshes.at(meshIndex).blas;
  }

  vk::Buffer SkinnedGeometry::getPosedBuffer(const size_t meshIndex) const
  {
    return *m_submeshes.at(meshIndex).vertexBuffer;
  }

  uint32_t SkinnedGeometry::getVertexCount(const size_t meshIndex) const
  {
    return m_submeshes.at(meshIndex).vertexCount;
  }

} // namespace vke
