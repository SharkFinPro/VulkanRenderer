#ifndef VKE_VOLUMESURFACE_H
#define VKE_VOLUMESURFACE_H

#include "VolumeChunking.h"
#include "components/logicalDevice/DeviceObject.h"
#include "VolumeLoading.h"
#include "VolumeMaterial.h"
#include "VolumePalette.h"
#include "VolumeScheduler.h"
#include "VolumeSource.h"
#include "utilities/Bounds.h"
#include "utilities/CompletionQueue.h"
#include "utilities/JobPool.h"
#include "utilities/TransformHistory.h"
#include "VolumeVertex.h"
#include <cstdint>
#include <deque>
#include <memory>
#include <optional>
#include <span>
#include <utility>
#include <vector>

namespace vke {

  class LogicalDevice;
  class Mesh;
  class SurfaceExtractor;
  class UploadQueue;

  // What a worker hands back for one chunk job.
  struct ChunkResult {
    std::shared_ptr<ChunkJob> job;
    SurfaceMesh mesh;
    bool failed = false;
    // Where a first-build result waiting for its mesh ranks, lowest first
    float key = 0.0f;
  };

  // A chunk's mesh as the renderer draws it. The mesh belongs to the surface and stays valid until the next frame's
  // update.
  struct DisplayedChunk {
    const Mesh* mesh = nullptr;
    // In the surface's local space
    AABB localBounds;
  };

  // The zero surface of a signed distance field the application owns (see VolumeSource), drawn by the engine. The
  // engine chunks the volume, extracts each chunk on the job pool, uploads the meshes, fills the surface in from the
  // views outward and then swaps edits in a batch at a time, so the application never sees a mesh. Create one with
  // AssetManager::createVolumeSurface and release it with AssetManager::release. Frame thread only.
  class VolumeSurface final : public DeviceObject {
  public:
    // Throws std::invalid_argument on a null source, a cell size that is not finite and positive, an invalid chunk size
    // or bounds, or sample bounds that do not contain the bounds. Schedules every chunk. The surface only observes the
    // job pool: without one, nothing is extracted.
    VolumeSurface(std::shared_ptr<LogicalDevice> logicalDevice,
                  std::shared_ptr<UploadQueue> uploadQueue,
                  std::weak_ptr<JobPool> jobPool,
                  const VolumeSurfaceDescription& description,
                  std::shared_ptr<const VolumeSource> source,
                  VolumePaletteContext paletteContext,
                  std::shared_ptr<VolumePalette> defaultPalette);

    // Cancels the jobs that have not started.
    ~VolumeSurface() override;

    // Reports that the samples in the region changed (see the thread rule on VolumeSource). The region is clipped to the
    // samples the surface can read (the sample bounds, and no more than one past the bounds), and an empty one does
    // nothing. The chunks it touches are extracted again and swap in together once every one of them is ready, so the
    // surface changes without cracks.
    void invalidate(const VolumeRegion& region);

    // The share of chunks waiting for an edit or the first extraction to show: 0 when the surface shows everything
    // reported so far.
    [[nodiscard]] float pendingFraction() const;

    // The same share of the chunks whose bounds come within radius of point, both in the surface's local space (cells
    // times the cell size): 0 once everything there shows, and 0 when no chunk is that near. Cheap enough to call every
    // frame, say to hold a loading screen. Throws std::invalid_argument unless point is finite and radius finite and
    // not negative.
    [[nodiscard]] float pendingFraction(glm::vec3 point,
                                        float radius) const;

    // Sets the materials that vertex material indices select (at most s_maxVolumeMaterials, see VolumeMaterial), at the
    // cost of building two texture arrays now. The textures are copied whole into the arrays, so replacing a palette
    // texture means calling this again. One that does not hold all of its mip levels, or holds them compressed
    // (EngineConfig::Assets::textureCompression), is read from the derived data cache or its file for it before this
    // returns, which takes as long as loading it uncompressed. An empty palette restores the default (eight flat
    // colors). An index at or above the palette's size wraps (index % size). Nothing is extracted again, and the
    // previous palette is retired, so frames in flight may still draw with it.
    // Call it only while the engine (the AssetManager that created the surface) is alive. Changes nothing when it throws:
    // std::invalid_argument on an invalid palette, std::runtime_error when a texture that has to be read again cannot be.
    // Frame thread only.
    void setPalette(std::span<const VolumeMaterial> palette);

    // The following are called by the engine.

    // Where the renderer was asked to draw the surface this frame, which orders its first build until the next frame
    // that submits it
    void noteSubmission(const glm::mat4& modelMatrix,
                        ViewMask viewMask);

    // Once per frame, in this order: beginUpdate takes the finished extractions and ranks them for the views, the build
    // calls create meshes while the frame's budget lasts, and endUpdate shows what is ready and hands the pool more
    // work.
    void beginUpdate(std::span<const VolumeView> views);

    // The mesh data of the next edit's result waiting for a mesh
    [[nodiscard]] std::optional<size_t> nextEditBytes() const;

    void buildNextEdit(VolumeMeshPacer& pacer);

    // The rank and mesh data of the first-build result to mesh next
    [[nodiscard]] std::optional<std::pair<float, size_t>> nextLoad() const;

    void buildNextLoad(VolumeMeshPacer& pacer);

    void endUpdate();

    // Stops all work; the surface keeps showing what it shows. Done when it is released.
    void cancel();

    [[nodiscard]] const VolumeSurfaceDescription& getDescription() const;

    // Whether the surface is drawn into shadow maps (default true). It is always lit and receives shadows.
    void setCastsShadows(bool castsShadows);

    [[nodiscard]] bool castsShadows() const;

    // The palette to draw with, never null while the surface is alive
    [[nodiscard]] const VolumePalette* getPalette() const;

    // The chunks to draw, in no particular order, valid until the next frame's update.
    [[nodiscard]] std::span<const DisplayedChunk> getDisplayedChunks() const;

    // The model matrix the renderer last submitted the surface with, and the one before, for the velocity buffer; kept
    // by the renderer, like RenderObject's.
    [[nodiscard]] TransformHistory& getTransformHistory() const;

  protected:
    // Cancels the work and lets go of the meshes, the palettes and the upload queue.
    void destroyVulkanObjects() override;

  private:
    // First-build extractions in the pool or waiting for a mesh: enough a worker that it is the budget, not this, that
    // paces the build, and few enough that a moved camera soon changes what comes next
    static constexpr size_t s_loadWindowPerWorker = 48;
    static constexpr size_t s_minimumLoadWindow = 256;
    static constexpr size_t s_maximumLoadWindow = 1024;

    using Scheduler = VolumeScheduler<std::shared_ptr<Mesh>>;

    std::shared_ptr<UploadQueue> m_uploadQueue;

    std::weak_ptr<JobPool> m_jobPool;

    VolumeSurfaceDescription m_description;

    std::shared_ptr<const VolumeSource> m_source;

    std::shared_ptr<const SurfaceExtractor> m_extractor;

    VolumeChunkGrid m_grid;

    CancellationToken m_cancellation;

    std::shared_ptr<CompletionQueue<ChunkResult>> m_results;

    Scheduler m_scheduler;

    bool m_cancelled = false;

    bool m_castsShadows = true;

    mutable TransformHistory m_transformHistory;

    // By chunk; null where a chunk shows nothing
    std::vector<std::shared_ptr<Mesh>> m_meshes;

    VolumePaletteContext m_paletteContext;
    std::shared_ptr<VolumePalette> m_defaultPalette;
    std::shared_ptr<VolumePalette> m_palette;

    // The non-null meshes with their bounds, rebuilt when a batch swaps
    std::vector<DisplayedChunk> m_displayed;
    bool m_displayedChanged = false;

    // Edits' results waiting for a mesh, oldest first, and the first build's, best last
    std::deque<ChunkResult> m_editResults;
    std::vector<ChunkResult> m_loadResults;

    VolumeJobQueue m_loadJobs;

    // Since the last update, and of the last frame that submitted the surface
    std::vector<VolumePlacement> m_submitted;
    std::vector<VolumePlacement> m_placements;
    std::vector<ChunkViewpoint> m_viewpoints;

    // What the chunks are ordered by when there is no viewpoint
    float m_unplacedKey = 0.0f;

    // Scratch reused by every call
    std::vector<uint32_t> m_touched;
    mutable std::vector<VolumeVertex> m_vertexScratch;
    Scheduler::JobList m_newJobs;
    // What this update hands the pool, at once
    std::vector<PrioritizedJob> m_batch;

    void scheduleAll();

    void submitNewJobs();

    // Hands the pool what submitNewJobs and submitLoadJobs gathered
    void submitBatch();

    [[nodiscard]] Job chunkTask(const std::shared_ptr<ChunkJob>& job) const;

    void submitLoadJobs();

    [[nodiscard]] float loadKey(uint32_t chunk) const;

    // Sorts the results into the two queues, taking those that need no mesh at once
    void takeResult(ChunkResult&& result);

    // Whether the result still has a mesh to build
    [[nodiscard]] bool needsMesh(const ChunkResult& result) const;

    void rankLoadResults();

    // Hands the result to the scheduler, with a mesh if it needs one
    void handleResult(ChunkResult& result,
                      VolumeMeshPacer* pacer,
                      VolumeMeshPacer::Kind kind);

    [[nodiscard]] std::shared_ptr<Mesh> createMesh(const SurfaceMesh& mesh) const;

    void swapReadyBatches();

    void rebuildDisplayed();
  };

} // namespace vke

#endif //VKE_VOLUMESURFACE_H
