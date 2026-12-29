#include "VolumeSurface.h"
#include "MarchingCubesExtractor.h"
#include "components/assets/objects/Mesh.h"
#include "components/logicalDevice/LogicalDevice.h"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <exception>
#include <iostream>
#include <limits>
#include <optional>
#include <stdexcept>
#include <utility>

namespace vke {

  namespace {

    const VolumeSource& requireSource(const std::shared_ptr<const VolumeSource>& source)
    {
      if (!source)
      {
        throw std::invalid_argument("A volume surface needs a source.");
      }

      return *source;
    }

    const VolumeSurfaceDescription& validate(const VolumeSurfaceDescription& description)
    {
      if (!std::isfinite(description.cellSize) || description.cellSize <= 0.0f)
      {
        throw std::invalid_argument("A volume surface's cell size must be finite and positive.");
      }

      return description;
    }

    [[nodiscard]] double steadySeconds()
    {
      return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
    }

    [[nodiscard]] size_t meshBytes(const SurfaceMesh& mesh)
    {
      return mesh.vertices.size() * sizeof(VolumeVertex) + mesh.indices.size() * sizeof(uint32_t);
    }

    // One chunk extraction as the job pool runs it. It holds shared state only, never the surface, so it may outlive it.
    struct ChunkTask {
      std::shared_ptr<const VolumeSource> source;
      std::shared_ptr<const SurfaceExtractor> extractor;
      std::shared_ptr<CompletionQueue<ChunkResult>> results;
      std::shared_ptr<ChunkJob> job;
      VolumeRegion region;
      CellRange cells;
      float cellSize = 1.0f;

      void operator()() const
      {
        // Another task of this job already ran it
        if (!job->tryStart())
        {
          return;
        }

        ChunkResult result { job, {}, false };

        try
        {
          extract(result.mesh);
        }
        catch (const std::exception& e)
        {
          std::cerr << "Volume chunk " << job->chunk << " failed: " << e.what() << std::endl;
          result.failed = true;
        }
        catch (...)
        {
          std::cerr << "Volume chunk " << job->chunk << " failed." << std::endl;
          result.failed = true;
        }

        if (result.failed)
        {
          result.mesh.clear();
        }

        // Before the push, so a result in the queue always belongs to a finished job
        job->setPhase(ChunkJob::Phase::finished);

        results->push(std::move(result));
      }

      void extract(SurfaceMesh& mesh) const
      {
        std::vector<float> distance(sampleCount(region));
        std::vector<uint8_t> material(sampleCount(region));

        // Pairs with the fence in VolumeScheduler::invalidate: either it sees started, or fill sees the edit
        std::atomic_thread_fence(std::memory_order_seq_cst);

        source->fill(region, 0, distance, material);

        extractor->extract({ region, distance, material }, cells, cellSize, mesh);
      }
    };

  } // namespace

  VolumeSurface::VolumeSurface(std::shared_ptr<LogicalDevice> logicalDevice,
                               std::shared_ptr<UploadQueue> uploadQueue,
                               std::weak_ptr<JobPool> jobPool,
                               const VolumeSurfaceDescription& description,
                               std::shared_ptr<const VolumeSource> source,
                               VolumePaletteContext paletteContext,
                               std::shared_ptr<VolumePalette> defaultPalette)
    : DeviceObject(std::move(logicalDevice), ResourceKind::volumeSurface),
      m_uploadQueue(std::move(uploadQueue)),
      m_jobPool(std::move(jobPool)),
      m_description(validate(description)),
      m_source(std::move(source)),
      m_extractor(std::make_shared<MarchingCubesExtractor>()),
      m_grid(requireSource(m_source).bounds(), m_source->sampleBounds(), description.chunkCells),
      m_results(std::make_shared<CompletionQueue<ChunkResult>>()),
      m_scheduler(m_grid.chunkCount()),
      m_meshes(m_grid.chunkCount()),
      m_paletteContext(std::move(paletteContext)),
      m_defaultPalette(std::move(defaultPalette)),
      m_palette(m_defaultPalette)
  {
    scheduleAll();
  }

  VolumeSurface::~VolumeSurface()
  {
    cancel();
  }

  void VolumeSurface::destroyVulkanObjects()
  {
    cancel();

    m_displayed.clear();
    m_meshes.clear();
    m_palette.reset();
    m_defaultPalette.reset();
    m_paletteContext = {};
    m_uploadQueue.reset();
  }

  void VolumeSurface::invalidate(const VolumeRegion& region)
  {
    if (m_cancelled)
    {
      return;
    }

    m_grid.touchedChunks(region, m_touched);

    m_scheduler.invalidate(m_touched, m_newJobs);

    // Now, not at the next update, so an edit's extraction has this frame to run in
    submitNewJobs();
    submitBatch();
  }

  float VolumeSurface::pendingFraction() const
  {
    return m_scheduler.pendingFraction();
  }

  float VolumeSurface::pendingFraction(const glm::vec3 point,
                                       const float radius) const
  {
    if (!std::isfinite(point.x) || !std::isfinite(point.y) || !std::isfinite(point.z) || !std::isfinite(radius) ||
        radius < 0.0f)
    {
      throw std::invalid_argument(
        "VolumeSurface::pendingFraction needs a finite point and a finite, non-negative radius.");
    }

    if (m_scheduler.pendingCount() == 0)
    {
      return 0.0f;
    }

    return pendingShareNear(
      m_grid.chunkCount(), point, radius,
      [this](const uint32_t chunk) {
        return m_grid.localBounds(chunk, m_description.cellSize);
      },
      [this](const uint32_t chunk) {
        return m_scheduler.isPending(chunk);
      });
  }

  void VolumeSurface::noteSubmission(const glm::mat4& modelMatrix,
                                     const ViewMask viewMask)
  {
    if (m_submitted.size() < s_maxChunkViewpoints)
    {
      m_submitted.push_back({ modelMatrix, viewMask });
    }
  }

  void VolumeSurface::beginUpdate(const std::span<const VolumeView> views)
  {
    if (m_cancelled)
    {
      return;
    }

    if (!m_submitted.empty())
    {
      m_placements.swap(m_submitted);
      m_submitted.clear();
    }

    m_results->drain([this](ChunkResult& result) {
      takeResult(std::move(result));
    });

    // Only the first build is ordered, so a settled surface does nothing here
    if (m_loadResults.empty() && m_loadJobs.waitingCount() == 0)
    {
      return;
    }

    // Until a frame submits it, the surface is taken to be where it was built
    static const VolumePlacement unplaced { glm::mat4(1.0f), ViewMask::all() };

    const std::span<const VolumePlacement> placements =
      m_placements.empty() ? std::span<const VolumePlacement>(&unplaced, 1) : std::span(m_placements);

    makeChunkViewpoints(placements, views, m_viewpoints);

    // Views but no viewpoint: every submission flattens the surface, so it waits for those that can be seen
    m_unplacedKey = views.empty() ? 0.0f : std::numeric_limits<float>::max();

    rankLoadResults();
  }

  std::optional<size_t> VolumeSurface::nextEditBytes() const
  {
    if (m_editResults.empty())
    {
      return std::nullopt;
    }

    return meshBytes(m_editResults.front().mesh);
  }

  void VolumeSurface::buildNextEdit(VolumeMeshPacer& pacer)
  {
    handleResult(m_editResults.front(), &pacer, VolumeMeshPacer::Kind::edit);

    m_editResults.pop_front();
  }

  std::optional<std::pair<float, size_t>> VolumeSurface::nextLoad() const
  {
    if (m_loadResults.empty())
    {
      return std::nullopt;
    }

    return std::pair { m_loadResults.back().key, meshBytes(m_loadResults.back().mesh) };
  }

  void VolumeSurface::buildNextLoad(VolumeMeshPacer& pacer)
  {
    handleResult(m_loadResults.back(), &pacer, VolumeMeshPacer::Kind::firstBuild);

    m_loadResults.pop_back();
  }

  void VolumeSurface::endUpdate()
  {
    if (m_cancelled)
    {
      return;
    }

    swapReadyBatches();

    submitNewJobs();

    submitLoadJobs();

    submitBatch();

    if (m_displayedChanged)
    {
      rebuildDisplayed();
    }
  }

  void VolumeSurface::cancel()
  {
    m_cancelled = true;

    m_cancellation.cancel();

    m_scheduler.cancelAll();

    m_newJobs.clear();

    m_loadJobs.clear();

    m_editResults.clear();

    m_loadResults.clear();
  }

  const VolumeSurfaceDescription& VolumeSurface::getDescription() const
  {
    return m_description;
  }

  void VolumeSurface::setCastsShadows(const bool castsShadows)
  {
    m_castsShadows = castsShadows;
  }

  bool VolumeSurface::castsShadows() const
  {
    return m_castsShadows;
  }

  void VolumeSurface::setPalette(const std::span<const VolumeMaterial> palette)
  {
    requireActive("VolumeSurface::setPalette");

    validateVolumePalette(palette);

    std::shared_ptr<VolumePalette> next = palette.empty() ? m_defaultPalette
                                                          : std::make_shared<VolumePalette>(m_paletteContext, palette);

    // Frames in flight may still bind the previous palette's set
    m_logicalDevice->retire(std::move(m_palette));

    m_palette = std::move(next);
  }

  const VolumePalette* VolumeSurface::getPalette() const
  {
    return m_palette.get();
  }

  TransformHistory& VolumeSurface::getTransformHistory() const
  {
    return m_transformHistory;
  }

  std::span<const DisplayedChunk> VolumeSurface::getDisplayedChunks() const
  {
    return m_displayed;
  }

  void VolumeSurface::scheduleAll()
  {
    m_grid.touchedChunks(m_grid.getBounds(), m_touched);

    m_scheduler.load(m_touched, m_newJobs);

    // Submitted by the updates, nearest the views first
    for (std::shared_ptr<ChunkJob>& job : m_newJobs)
    {
      m_loadJobs.add(std::move(job));
    }

    m_newJobs.clear();
  }

  void VolumeSurface::submitNewJobs()
  {
    for (const std::shared_ptr<ChunkJob>& job : m_newJobs)
    {
      m_batch.push_back({ chunkTask(job), 0 });
    }

    m_newJobs.clear();
  }

  void VolumeSurface::submitBatch()
  {
    if (const std::shared_ptr<JobPool> pool = m_jobPool.lock(); pool && !m_batch.empty())
    {
      pool->submit(m_batch, m_cancellation);
    }

    m_batch.clear();
  }

  Job VolumeSurface::chunkTask(const std::shared_ptr<ChunkJob>& job) const
  {
    ChunkTask task;
    task.source = m_source;
    task.extractor = m_extractor;
    task.results = m_results;
    task.job = job;
    task.region = m_grid.fetchRegion(job->chunk);
    task.cells = m_grid.cellRange(job->chunk);
    task.cellSize = m_description.cellSize;

    return Job(std::move(task));
  }

  void VolumeSurface::submitLoadJobs()
  {
    const std::shared_ptr<JobPool> pool = m_jobPool.lock();

    if (!pool)
    {
      return;
    }

    m_loadJobs.submitNearest(
      std::clamp(s_loadWindowPerWorker * pool->workerCount(), s_minimumLoadWindow, s_maximumLoadWindow),
      [this](const ChunkJob& job) {
        return loadKey(job.chunk);
      },
      [this](const std::shared_ptr<ChunkJob>& job, const float key) {
        m_batch.push_back({ chunkTask(job), chunkLoadPriority(key) });
      });
  }

  float VolumeSurface::loadKey(const uint32_t chunk) const
  {
    return chunkLoadKey(m_grid.localBounds(chunk, m_description.cellSize), m_viewpoints, m_unplacedKey);
  }

  void VolumeSurface::takeResult(ChunkResult&& result)
  {
    if (!needsMesh(result))
    {
      handleResult(result, nullptr, VolumeMeshPacer::Kind::edit);
    }
    else if (result.job->firstBuild)
    {
      m_loadResults.push_back(std::move(result));
    }
    else
    {
      m_editResults.push_back(std::move(result));
    }
  }

  bool VolumeSurface::needsMesh(const ChunkResult& result) const
  {
    // A result about to be discarded is not worth a GPU mesh
    return !result.failed && !result.mesh.indices.empty() && m_scheduler.wantsResult(result.job);
  }

  void VolumeSurface::rankLoadResults()
  {
    // An edit may have moved a waiting result into its batch or made it stale
    std::erase_if(m_loadResults, [this](ChunkResult& result) {
      if (result.job->firstBuild && needsMesh(result))
      {
        return false;
      }

      takeResult(std::move(result));

      return true;
    });

    for (ChunkResult& result : m_loadResults)
    {
      result.key = loadKey(result.job->chunk);
    }

    std::ranges::sort(m_loadResults, std::ranges::greater {}, &ChunkResult::key);
  }

  void VolumeSurface::handleResult(ChunkResult& result,
                                   VolumeMeshPacer* pacer,
                                   const VolumeMeshPacer::Kind kind)
  {
    std::optional<std::shared_ptr<Mesh>> mesh;
    bool failed = result.failed;

    if (pacer != nullptr && needsMesh(result))
    {
      try
      {
        pacer->build(kind, meshBytes(result.mesh), steadySeconds, [this, &mesh, &result] {
          mesh = createMesh(result.mesh);
        });
      }
      catch (const std::exception& e)
      {
        std::cerr << "Volume chunk " << result.job->chunk << " mesh failed: " << e.what() << std::endl;
        failed = true;
      }
    }

    m_loadJobs.delivered(*result.job);

    m_scheduler.onResult(result.job, std::move(mesh), failed, m_newJobs);
  }

  std::shared_ptr<Mesh> VolumeSurface::createMesh(const SurfaceMesh& mesh) const
  {
    // The mesh copies the bytes at creation, so the scratch is free again when this returns
    m_vertexScratch.clear();

    for (const SurfaceVertex& vertex : mesh.vertices)
    {
      m_vertexScratch.push_back({
        .position = vertex.position,
        .normal = vertex.normal,
        .materials = vertex.materials,
        .weights = vertex.weights
      });
    }

    const MeshCreateInfo createInfo {
      .vertexData = std::as_bytes(std::span<const VolumeVertex>(m_vertexScratch)),
      .vertexStride = sizeof(VolumeVertex),
      .positionOffset = offsetof(VolumeVertex, position),
      .indices = mesh.indices,
      .buildBLAS = true
    };

    return std::make_shared<Mesh>(m_logicalDevice, m_uploadQueue, createInfo);
  }

  void VolumeSurface::swapReadyBatches()
  {
    m_scheduler.collectSwaps(
      [](const std::shared_ptr<Mesh>& mesh) {
        return mesh->isReady();
      },
      [this](const uint32_t chunk, std::optional<std::shared_ptr<Mesh>>&& mesh) {
        m_meshes[chunk] = mesh ? std::move(*mesh) : nullptr;
        m_displayedChanged = true;
      });
  }

  void VolumeSurface::rebuildDisplayed()
  {
    m_displayed.clear();

    for (uint32_t chunk = 0; chunk < m_meshes.size(); ++chunk)
    {
      if (m_meshes[chunk])
      {
        m_displayed.push_back({ m_meshes[chunk].get(), m_grid.localBounds(chunk, m_description.cellSize) });
      }
    }

    m_displayedChanged = false;
  }

} // namespace vke
