#include "ModelLodBuilder.h"
#include "Model.h"
#include "components/uploadQueue/UploadQueue.h"
#include <algorithm>
#include <exception>
#include <iostream>
#include <limits>
#include <utility>

namespace vke {

  namespace {

    // The most triangles of the models being worked on at once, unless there is only one: a job needs up to about 150
    // bytes for each
    constexpr size_t maxTrianglesInFlight = 4'000'000;

    // Behind all visible work: volume surface chunks run below 0 too in a first build (chunkLoadPriority), and until they
    // are there the surface has holes, while a model without levels only costs more to draw
    constexpr int jobPriority = std::numeric_limits<int>::min();

    [[nodiscard]] size_t triangleCount(const Model& model)
    {
      return model.getIndices().size() / 3;
    }

    // Half of the workers at most, so that jobs of the engine's other systems never wait for a whole model
    [[nodiscard]] size_t maxBuilds(const JobPool& pool)
    {
      return std::max<size_t>(pool.workerCount() / 2, 1);
    }

    [[nodiscard]] ModelLods tryGenerate(const ModelGeometry& geometry,
                                        const CancellationToken& cancellation)
    {
      try
      {
        return generateModelLods(geometry.vertices, geometry.indices, cancellation);
      }
      catch (const std::exception& e)
      {
        // Out of memory: the model draws whole
        std::cerr << "Making a model's levels of detail failed: " << e.what() << std::endl;
      }

      return {};
    }

  } // namespace

  ModelLodBuilder::ModelLodBuilder(std::weak_ptr<JobPool> jobPool,
                                   std::shared_ptr<UploadQueue> uploadQueue)
    : m_jobPool(std::move(jobPool)),
      m_uploadQueue(std::move(uploadQueue)),
      m_results(std::make_shared<CompletionQueue<Result>>())
  {
  }

  ModelLodBuilder::~ModelLodBuilder()
  {
    cancel();
  }

  void ModelLodBuilder::add(const std::shared_ptr<Model>& model)
  {
    if (triangleCount(*model) < s_minModelLodTriangles)
    {
      return;
    }

    // While nothing takes models from the front, released ones would pile up
    if (m_waiting.size() >= m_waitingPruneThreshold)
    {
      std::erase_if(m_waiting, [](const std::weak_ptr<Model>& waiting) { return waiting.expired(); });

      m_waitingPruneThreshold = std::max<size_t>(m_waiting.size() * 2, 64);
    }

    m_waiting.push_back(model);
  }

  void ModelLodBuilder::setEnabled(const bool enabled)
  {
    m_enabled = enabled;
  }

  void ModelLodBuilder::update()
  {
    if (!m_builds.empty())
    {
      cancelReleased();

      uploadFinished();
    }

    startBuilds();
  }

  void ModelLodBuilder::cancel() const
  {
    for (const Build& build : m_builds)
    {
      build.cancellation.cancel();
    }
  }

  void ModelLodBuilder::startBuilds()
  {
    if (!m_enabled || m_waiting.empty())
    {
      return;
    }

    const std::shared_ptr<JobPool> pool = m_jobPool.lock();

    if (!pool)
    {
      return;
    }

    while (!m_waiting.empty() && m_builds.size() < maxBuilds(*pool))
    {
      const std::shared_ptr<Model> model = m_waiting.front().lock();

      if (model)
      {
        if (!m_builds.empty() && m_trianglesInFlight + triangleCount(*model) > maxTrianglesInFlight)
        {
          return;
        }

        startBuild(*pool, model);
      }

      m_waiting.pop_front();
    }
  }

  void ModelLodBuilder::startBuild(JobPool& pool,
                                   const std::shared_ptr<Model>& model)
  {
    Build build { .id = ++m_nextId, .model = model, .triangles = triangleCount(*model) };

    // The pool drops a job it was told is cancelled without running it, so the job checks the token itself: every one
    // that runs reports a result, which is what ends the build
    pool.submit(Job([id = build.id, geometry = model->getGeometry(), cancellation = build.cancellation,
                     results = m_results] {
      results->push({ .id = id, .lods = tryGenerate(*geometry, cancellation) });
    }), jobPriority);

    m_trianglesInFlight += build.triangles;
    m_builds.push_back(std::move(build));
  }

  void ModelLodBuilder::cancelReleased() const
  {
    for (const Build& build : m_builds)
    {
      if (build.model.expired())
      {
        build.cancellation.cancel();
      }
    }
  }

  void ModelLodBuilder::uploadFinished()
  {
    m_results->drain([this](Result& result) {
      m_finished.push_back(std::move(result));
    });

    // What the queue already holds goes first. The staging buffers are written here, so this bounds the frame's work too.
    const uint64_t budget = m_uploadQueue->getBytesPerFrame();

    while (!m_finished.empty())
    {
      const uint64_t bytes = m_finished.front().lods.indices.size() * sizeof(uint32_t);
      const uint64_t pending = m_uploadQueue->getPendingBytes();

      // An upload larger than the budget goes alone
      if (bytes > 0 && pending > 0 && pending + bytes > budget)
      {
        return;
      }

      const Result result = std::move(m_finished.front());
      m_finished.pop_front();

      finishBuild(result);
    }
  }

  void ModelLodBuilder::finishBuild(const Result& result)
  {
    const auto build = std::ranges::find(m_builds, result.id, &Build::id);

    if (const std::shared_ptr<Model> model = build->model.lock(); model && !result.lods.levels.empty())
    {
      // Without memory for them the model draws whole
      static_cast<void>(model->uploadLods(result.lods, *m_uploadQueue));
    }

    m_trianglesInFlight -= build->triangles;
    m_builds.erase(build);
  }

} // namespace vke
