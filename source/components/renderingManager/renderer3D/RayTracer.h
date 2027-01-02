#ifndef VULKANPROJECT_RAYTRACER_H
#define VULKANPROJECT_RAYTRACER_H

#include "components/logicalDevice/MemoryRecovery.h"
#include "components/logicalDevice/MemoryRetry.h"
#include "components/logicalDevice/PooledMemory.h"
#include "ObjectFlags.h"
#include "RayViewClasses.h"
#include "StaticShadowSet.h"
#include "TracedChanges.h"
#include "foliage/FoliageLayout.h"
#include "utilities/SubmissionWatch.h"
#include "utilities/TextureSlots.h"
#include <array>
#include <cstddef>
#include <glm/mat4x4.hpp>
#include <glm/vec3.hpp>
#include <vulkan/vulkan_raii.hpp>
#include <memory>
#include <span>
#include <vector>

namespace vke {

  class AssetManager;
  class JobPool;
  class Cloud;
  class DescriptorSet;
  class FoliageTracer;
  class LightingManager;
  class LogicalDevice;
  class Mesh;
  class PipelineManager;
  struct RenderInfo;
  class RenderObject;
  class Texture;
  class UniformBuffer;
  class VolumePalette;

  struct MeshInfo {
    // RenderObject::getTextureTransform
    glm::vec4 textureTransform { 1.0f, 1.0f, 0.0f, 0.0f };
    // The model's own buffers, which the hit shaders read through buffer references
    vk::DeviceAddress vertexAddress = 0;
    vk::DeviceAddress indexAddress = 0;
    uint32_t textureIndex = 0;
    uint32_t specularIndex = 0;
    float reflectivity = 0.0f;
    float refractivity = 0.0f;
    float indexOfRefraction = 1.0f;
    uint32_t flags = 0; // ObjectFlags.h
    // Rays pass the texels of the texture at textureIndex with less alpha; 0 for an instance that is opaque
    float alphaCutoff = 0.0f;
    // std430 rounds the struct up to its vec4's alignment
    float padding = 0.0f;
  };

  static_assert(sizeof(MeshInfo) == 64 && offsetof(MeshInfo, textureTransform) == 0 &&
                offsetof(MeshInfo, vertexAddress) == 16 && offsetof(MeshInfo, indexAddress) == 24 &&
                offsetof(MeshInfo, textureIndex) == 32 && offsetof(MeshInfo, specularIndex) == 36 &&
                offsetof(MeshInfo, reflectivity) == 40 && offsetof(MeshInfo, refractivity) == 44 &&
                offsetof(MeshInfo, indexOfRefraction) == 48 && offsetof(MeshInfo, flags) == 52 &&
                offsetof(MeshInfo, alphaCutoff) == 56 && offsetof(MeshInfo, padding) == 60,
                "MeshInfo must match the std430 layout in HitGeometry.glsl");

  // One displayed chunk of a volume surface: its mesh (which must have a BLAS), the surface's model matrix and its TLAS
  // instance mask (the view classes that see it, plus the light classes it shadows when it casts traced shadows).
  struct TracedVolumeChunk {
    const Mesh* mesh = nullptr;
    glm::mat4 modelMatrix{1.0f};
    uint32_t instanceMask = s_allViewClassesMask | s_shadowCasterInstanceMask;
    const VolumePalette* palette = nullptr;
  };

  // Distinct volume surface palettes one traced frame can use (binding 9 holds an albedo and a specular array each);
  // chunks of any further palette are shaded with the first palette seen.
  inline constexpr uint32_t s_maxTracedVolumePalettes = 32;

  // What the volume closest hit shader reads through buffer references; 32 bytes, as std430 lays it out. The palette
  // index selects the palette's arrays in binding 9 (2i albedo, 2i + 1 specular).
  struct VolumeChunkInfo {
    vk::DeviceAddress vertexAddress = 0;
    vk::DeviceAddress indexAddress = 0;
    vk::DeviceAddress paletteDataAddress = 0;
    uint32_t paletteIndex = 0;
    uint32_t padding = 0;
  };

  static_assert(sizeof(VolumeChunkInfo) == 32);

  // The render objects a frame traces and what the renderer knows of them
  struct TracedObjects {
    std::span<RenderObject* const> objects;
    // The TLAS instance mask of each
    std::span<const uint32_t> instanceMasks;
    // The alpha each is cut out below, 0 for none
    std::span<const float> alphaCutoffs;
    // Equal to an earlier frame's: the list, every object of it, its mask and its cutoff are what they were then
    uint64_t version = 0;
    // How this version differs from the one before: any object may, or those of these indices, changed in any way or
    // only in their texture's scroll
    bool whole = true;
    std::span<const uint32_t> changed;
    std::span<const uint32_t> scrolled;
  };

  class RayTracer {
  public:
    // skyUniform is the renderer's, which it records for each view before the view is traced
    RayTracer(std::shared_ptr<LogicalDevice> logicalDevice,
              const std::shared_ptr<AssetManager>& assetManager,
              vk::DescriptorPool descriptorPool,
              std::shared_ptr<UniformBuffer> skyUniform);

    ~RayTracer();

    // The part of ray tracing that does not depend on the view, recorded once per frame: the foliage triangles and their
    // BLAS, the static shadow BLAS when it changes, the TLAS and the barrier that orders them before the traces.
    // renderInfo gives the command buffer and the frame. False when there was nothing to trace, which leaves traceView
    // with nothing to do. Objects of an unchanged version are not compared, and are read only for a buffer that lacks
    // them or when the merged casters or the light classes change.
    [[nodiscard]] bool prepare(const RenderInfo* renderInfo,
                               const std::shared_ptr<PipelineManager>& pipelineManager,
                               const TracedObjects& objects,
                               const std::shared_ptr<Cloud>& cloud,
                               std::span<const TracedVolumeChunk> volumeChunks,
                               const FoliageSubmissions& foliage);

    // The instance mask bits the frame's view and light classes use; before prepare
    void setInstanceBits(const RayInstanceBits bits)
    {
      if (bits != m_instanceBits)
      {
        m_instanceBits = bits;
        m_instanceBitsMoved = true;
      }
    }

    // Merges the shadow casters that hold still into one BLAS (on by default). Turning it off releases that BLAS and
    // gives the casters their shadow bit back from the next prepare.
    void setStaticShadowCasterMerging(bool merges);

    // At the start of each frame
    void beginFrame();

    // Once the frame is submitted. What prepare recorded in one that never is, is built again by the next prepare.
    void submitted();

    // The frame's ray tracing set, with its TLAS, after prepare returned true in that frame
    [[nodiscard]] vk::DescriptorSet getDescriptorSet(uint32_t currentFrame) const;

    // Records the view's camera into the frame's buffer; once per view, with the barriers
    // Renderer3D::recordViewUniforms issues around it. cullMask is the view's class bit (RayViewClasses::getCullMask),
    // which its rays take as their cull mask.
    void recordViewUniforms(const RenderInfo& renderInfo,
                            uint32_t cullMask) const;

    // Traces the view into the images of outputDescriptorSet (the ray tracing output set: color at binding 0, depth at
    // binding 1), after prepare returned true in the same frame and recordViewUniforms recorded the view's camera.
    void traceView(const RenderInfo* renderInfo,
                   const std::shared_ptr<PipelineManager>& pipelineManager,
                   const std::shared_ptr<LightingManager>& lightingManager,
                   vk::DescriptorSet outputDescriptorSet);

    // The same in one compute shader with ray queries, for a view whose RenderInfo::rayPath says so. gbufferDescriptorSet
    // is the view's G-buffer set for RayTracedPath::rayQueryGBuffer, else null.
    void shadeView(const RenderInfo* renderInfo,
                   const std::shared_ptr<PipelineManager>& pipelineManager,
                   const std::shared_ptr<LightingManager>& lightingManager,
                   vk::DescriptorSet outputDescriptorSet,
                   vk::DescriptorSet gbufferDescriptorSet) const;

  private:
    // Memory is declared first so that, on destruction, the buffer goes before the memory bound to it.
    struct DeviceBuffer {
      PooledMemory memory;
      vk::raii::Buffer buffer = nullptr;
    };

    // A host-visible, coherent buffer that stays mapped for its whole life.
    struct MappedBuffer {
      PooledMemory memory;
      vk::raii::Buffer buffer = nullptr;
      void* data = nullptr;
      vk::DeviceSize size = 0;
    };

    // Resources written every frame, one set per frame in flight. A set is only touched again once
    // FrameScheduler::beginFrame has waited for the frame that last used it, so it is rewritten in place. It
    // is only reallocated when the scene outgrows it, and the replaced buffers are retired.
    struct FrameResources {
      // Instances the TLAS buffers are sized for.
      uint32_t instanceCapacity = 0;
      // The TracedChanges frame the objects' instances and mesh infos were last written in, 0 for a new buffer
      uint64_t instancesWrittenAt = 0;
      uint64_t meshInfosWrittenAt = 0;
      MappedBuffer instances;
      vk::DeviceAddress instancesAddress = 0;

      DeviceBuffer tlasBuffer;
      vk::raii::AccelerationStructureKHR tlas = nullptr;
      vk::WriteDescriptorSetAccelerationStructureKHR tlasInfo{};

      DeviceBuffer scratch;
      vk::DeviceSize scratchSize = 0;
      vk::DeviceAddress scratchAddress = 0;

      MappedBuffer meshInfos;
      vk::DescriptorBufferInfo meshInfoInfo = { nullptr, 0, vk::WholeSize };

      MappedBuffer volumeChunkInfos;
      vk::DescriptorBufferInfo volumeChunkInfoInfo = { nullptr, 0, vk::WholeSize };

      MappedBuffer foliageGeometryInfos;
      vk::DescriptorBufferInfo foliageGeometryInfoInfo = { nullptr, 0, vk::WholeSize };

      // One per geometry of the static shadow BLAS build, written only in frames that rebuild it
      MappedBuffer staticShadowTransforms;
    };

    std::shared_ptr<LogicalDevice> m_logicalDevice;

    // The engine's pool, which fills the TLAS instances of a large scene; weak, as the asset manager holds it
    std::weak_ptr<JobPool> m_jobPool;

    std::vector<FrameResources> m_frameResources;

    std::shared_ptr<UniformBuffer> m_cameraUniformRT;

    std::shared_ptr<UniformBuffer> m_skyUniform;

    std::shared_ptr<DescriptorSet> m_rayTracingDescriptorSet;

    // The texture array binding holds this many textures (PhysicalDevice::getRayTracingTextureCapacity), the same count
    // its layout and the descriptor pool are sized with. The objects' slots are in first-seen order, kept while their
    // textures are (TracedChanges), and foliage takes further ones every frame. The image infos are read anew each
    // frame, as texture residency replaces views; capacity is kept, so a frame allocates nothing. A texture past the
    // capacity uses slot 0.
    TextureSlots m_textureSlots;
    // The objects' textures by slot
    std::vector<const void*> m_tracedTextures;
    std::vector<vk::DescriptorImageInfo> m_textureImageInfos;
    bool m_warnedTextureOverflow = false;

    // This frame's distinct volume palettes in first-seen order, and their arrays' image infos (albedo at 2i, specular
    // at 2i + 1); rebuilt by updateVolumeChunkInfos, so their capacity is kept
    std::vector<const VolumePalette*> m_volumePalettes;
    std::array<vk::DescriptorImageInfo, 2 * s_maxTracedVolumePalettes> m_volumePaletteImageInfos{};

    // Scratch for updateRTDescriptorSet, which runs every frame: 7 fixed bindings, the palette arrays and the texture array.
    std::array<vk::WriteDescriptorSet, 9> m_descriptorWrites{};

    std::shared_ptr<UniformBuffer> m_cloudUniform;

    // Generates the frame's foliage triangles and builds their BLAS, the one TLAS instance after the cloud
    std::unique_ptr<FoliageTracer> m_foliageTracer;

    RayInstanceBits m_instanceBits {};

    // What of the traced objects changed, so that the rest is neither read nor written
    TracedChanges m_traced;
    bool m_instanceBitsMoved = false;
    // The merged casters or their BLAS changed since the last TLAS build, which every instance's mask follows
    bool m_mergedCastersMoved = false;

    // The still shadow casters in one world space BLAS, which only shadow rays meet (null when it holds nothing)
    bool m_mergesStaticShadows = true;
    StaticShadowSet m_staticShadowSet;
    std::vector<StaticShadowSet::Caster> m_shadowCasters;
    std::vector<StaticShadowSet::ChangedCaster> m_changedShadowCasters;
    // The TracedChanges frame of the set's last update, 0 for a new set
    uint64_t m_shadowSetUpdatedAt = 0;
    // For the BLAS and its scratch, in frames that trace; the longest wait is minutes, since a still scene that never
    // fits gains nothing from another attempt
    static constexpr MemoryRetry s_newStaticShadowRetry { 240, 15360 };
    MemoryRetry m_staticShadowRetry = s_newStaticShadowRetry;
    // What the build being made needs, or 0 while that is not known
    vk::DeviceSize m_staticShadowBytes = 0;
    bool m_warnedStaticShadowMemory = false;

    // prepare's objectAlphaCutoffs, for the length of that call
    std::span<const float> m_objectAlphaCutoffs;
    DeviceBuffer m_staticShadowBlasBuffer;
    vk::raii::AccelerationStructureKHR m_staticShadowBlas = nullptr;
    // Its builds, and their losses when it was last built
    SubmissionWatch m_staticShadowBuilds;
    uint64_t m_staticShadowLosses = 0;

    // Scratch for the build's inputs, kept so that a rebuild allocates nothing on the host
    std::vector<vk::AccelerationStructureGeometryKHR> m_shadowGeometries;
    std::vector<vk::AccelerationStructureBuildRangeInfoKHR> m_shadowBuildRanges;
    std::vector<uint32_t> m_shadowTriangleCounts;

    // Finds the objects that changed, reading none when the version and the models' buffers did not, only the listed
    // ones when they are few and follow the last comparison's version, and gives their textures slots
    void compareTracedObjects(const TracedObjects& objects);

    // The image info of every texture the objects use
    void refreshTextureImageInfos();

    void warnTextureOverflow();

    // Rebuilds the static shadow BLAS in the frames where its casters change
    void updateStaticShadows(const RenderInfo* renderInfo,
                             std::span<RenderObject* const> renderObjects,
                             std::span<const uint32_t> objectInstanceMasks);

    // Gives the set the casters, all when the list is not the one it last had; true when the merged ones changed
    [[nodiscard]] bool updateStaticShadowSet(std::span<RenderObject* const> renderObjects,
                                             std::span<const uint32_t> objectInstanceMasks);

    [[nodiscard]] StaticShadowSet::Caster makeShadowCaster(RenderObject& renderObject,
                                                           uint32_t instanceMask,
                                                           float alphaCutoff) const;

    void resetStaticShadowSet();

    // Whether to merge this frame: false when merging is off, or waits for memory
    [[nodiscard]] bool mergesStaticShadowsNow();

    // Builds the BLAS of the casters that merge now, or leaves every caster its own instance when there is no memory
    void rebuildStaticShadows(const RenderInfo* renderInfo,
                              std::span<RenderObject* const> renderObjects);

    // Leaves every caster its own instance until m_staticShadowRetry says to try again
    void stopMergingForMemory(const char* error);

    // Records the build, ahead of the frame's TLAS build
    void buildStaticShadowBLAS(const RenderInfo* renderInfo,
                               std::span<RenderObject* const> renderObjects);

    // Fills the build's inputs from the merged casters
    void collectStaticShadowGeometries(uint32_t currentFrame,
                                       std::span<RenderObject* const> renderObjects);

    void recordStaticShadowBuild(const RenderInfo* renderInfo);

    [[nodiscard]] DeviceBuffer createDeviceBuffer(vk::DeviceSize size,
                                                  vk::BufferUsageFlags usage,
                                                  MemoryRecovery recovery) const;

    // Leaves no static shadow BLAS. Returns the old one, null when there was none, for the caller to retire: frames
    // still in flight trace it.
    [[nodiscard]] std::shared_ptr<void> takeStaticShadowBLAS();

    [[nodiscard]] bool isStaticShadowCaster(size_t objectIndex) const;

    [[nodiscard]] static vk::TransformMatrixKHR toTransformMatrix(const glm::mat4& matrix);

    // Orders this frame's TLAS build before the trace.
    static void recordTraceInputBarrier(const RenderInfo* renderInfo);

    // Written every frame, so a frame without a cloud says so and nothing is shadowed by the last one
    void updateCloudUniform(uint32_t currentFrame,
                            const std::shared_ptr<Cloud>& cloud) const;

    // Records the builds this frame needs, the TLAS last.
    void buildAccelerationStructures(const RenderInfo* renderInfo,
                                     const TracedObjects& objects,
                                     const std::shared_ptr<Cloud>& cloud,
                                     std::span<const TracedVolumeChunk> volumeChunks,
                                     bool tracesFoliage);

    // Records a build of this frame's TLAS into the frame's command buffer.
    void buildTLAS(const RenderInfo* renderInfo,
                   std::span<RenderObject* const> renderObjects,
                   std::span<const uint32_t> objectInstanceMasks,
                   const std::shared_ptr<Cloud>& cloud,
                   std::span<const TracedVolumeChunk> volumeChunks,
                   bool tracesFoliage);

    void reserveTLAS(FrameResources& frame,
                     uint32_t instanceCount) const;

    [[nodiscard]] vk::AccelerationStructureBuildSizesInfoKHR getTLASBuildSizes(uint32_t instanceCount) const;

    void recreateTLAS(FrameResources& frame,
                      vk::DeviceSize size) const;

    void reserveScratch(FrameResources& frame,
                        vk::DeviceSize size) const;

    void populateInstances(vk::AccelerationStructureInstanceKHR* instances,
                           std::span<RenderObject* const> renderObjects,
                           std::span<const uint32_t> objectInstanceMasks,
                           const std::shared_ptr<Cloud>& cloud,
                           std::span<const TracedVolumeChunk> volumeChunks,
                           bool tracesFoliage,
                           uint32_t currentFrame);

    // The render objects' instances, the first in the TLAS: those the frame's buffer lacks
    void populateObjectInstances(FrameResources& frame,
                                 std::span<RenderObject* const> renderObjects,
                                 std::span<const uint32_t> objectInstanceMasks);

    [[nodiscard]] vk::AccelerationStructureInstanceKHR makeObjectInstance(const RenderObject& renderObject,
                                                                          uint32_t objectIndex,
                                                                          uint32_t instanceMask) const;

    // The mask's low bits are the view classes that see the instance and its high ones the light classes it shadows
    // (RayViewClasses.h)
    [[nodiscard]] vk::AccelerationStructureInstanceKHR makeInstance(const glm::mat4& modelMatrix,
                                                                    vk::AccelerationStructureKHR blas,
                                                                    uint32_t customIndex,
                                                                    uint32_t hitGroupOffset,
                                                                    uint32_t mask,
                                                                    vk::GeometryInstanceFlagsKHR flags = {}) const;

    // For a BLAS whose owner kept its device address (Model, Mesh)
    [[nodiscard]] static vk::AccelerationStructureInstanceKHR makeInstance(const glm::mat4& modelMatrix,
                                                                           vk::DeviceAddress blasAddress,
                                                                           uint32_t customIndex,
                                                                           uint32_t hitGroupOffset,
                                                                           uint32_t mask,
                                                                           vk::GeometryInstanceFlagsKHR flags = {});

    // parallelRanges on the engine's pool, as TracedChanges takes it
    [[nodiscard]] auto parallelInstances() const;

    void updateMeshInfos(FrameResources& frame,
                         std::span<RenderObject* const> renderObjects);

    [[nodiscard]] MeshInfo makeMeshInfo(const RenderObject& renderObject,
                                        uint32_t objectIndex) const;

    // The index of the palette among this frame's, adding it when there is room
    [[nodiscard]] uint32_t getVolumePaletteIndex(const VolumePalette* palette);

    void updateVolumeChunkInfos(FrameResources& frame,
                                std::span<const TracedVolumeChunk> volumeChunks);

    // Fills binding 10 from the foliage tracer's geometries; call after updateMeshInfos, which restarts the texture array
    void updateFoliageGeometryInfos(FrameResources& frame,
                                    bool tracesFoliage,
                                    uint32_t currentFrame);

    [[nodiscard]] uint32_t getTextureIndex(const Texture* texture);

    void reserveMappedBuffer(MappedBuffer& mappedBuffer,
                             vk::DeviceSize size,
                             vk::BufferUsageFlags usage) const;

    void updateRTDescriptorSet(uint32_t currentFrame);

    // Fills m_descriptorWrites for one frame's set and returns how many writes it holds.
    [[nodiscard]] uint32_t fillRTDescriptorWrites(vk::DescriptorSet descriptorSet,
                                                  uint32_t currentFrame);
  };
} // vke

#endif //VULKANPROJECT_RAYTRACER_H