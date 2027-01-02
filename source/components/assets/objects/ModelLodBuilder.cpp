#include "ModelLodBuilder.h"
#include "Model.h"
#include "components/assets/cache/DerivedDataCache.h"
#include "components/uploadQueue/UploadQueue.h"
#include "utilities/UploadSchedule.h"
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

    // Half of the workers at most, so that the engine's other jobs find a free one while models take seconds each. With
    // a single worker they do wait for the model it is on.
    [[nodiscard]] size_t maxBuilds(const JobPool& pool)
    {
      return std::max<size_t>(pool.workerCount() / 2, 1);
    }

    [[nodiscard]] MadeLevels tryMake(const ModelSource& source,
                                     const CancellationToken& cancellation)
    {
      try
      {
        return makeLevels(source, cancellation);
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
    if (model->hasLevels())
    {
      awaitCache(model);
      return;
    }

    if (model->getTriangleCount() < s_minModelLodTriangles)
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

  bool ModelLodBuilder::isEnabled() const
  {
    return m_enabled;
  }

  void ModelLodBuilder::update()
  {
    if (!m_builds.empty())
    {
      cancelReleased();

      uploadFinished();
    }

    if (!m_storing.empty())
    {
      releaseStored();
    }

    startBuilds();
  }

  void ModelLodBuilder::awaitCache(const std::shared_ptr<Model>& model)
  {
    if (model->m_sourceHold.receipt)
    {
      m_storing.push_back({ .model = model, .receipt = model->m_sourceHold.receipt });
    }
  }

  void ModelLodBuilder::releaseStored()
  {
    std::erase_if(m_storing, [this](const Storing& storing) {
      if (storing.receipt->getState() == CacheReceipt::State::waiting)
      {
        return false;
      }

      if (const std::shared_ptr<Model> model = storing.model.lock())
      {
        freeLater(model->releaseSource());
      }

      return true;
    });
  }

  template <typename T>
  void ModelLodBuilder::freeLater(T freed) const
  {
    if (const std::shared_ptr<JobPool> pool = m_jobPool.lock())
    {
      pool->submit(Job([freed = std::move(freed)] {}), jobPriority);
    }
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
        if (!m_builds.empty() && m_trianglesInFlight + model->getTriangleCount() > maxTrianglesInFlight)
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
    Build build { .id = ++m_nextId, .model = model, .triangles = model->getTriangleCount() };

    // The pool drops a job it was told is cancelled without running it, so the job checks the token itself: every one
    // that runs reports a result, which is what ends the build
    pool.submit(Job([id = build.id, source = model->getSource(), cancellation = build.cancellation,
                     results = m_results] {
      results->push({ .id = id, .made = tryMake(source, cancellation) });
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

    while (!m_finished.empty() && uploadFirst())
    {
      finishFirst();
    }
  }

  bool ModelLodBuilder::uploadFirst()
  {
    const auto& [id, made] = m_finished.front();
    const ModelLods& lods = made.lods;
    const std::shared_ptr<Model> model = std::ranges::find(m_builds, id, &Build::id)->model.lock();

    if (!model || lods.levels.empty())
    {
      return true;
    }

    // What the queue already holds goes first. The staging buffers are made and written here, so this bounds the frame's
    // work too.
    const uint64_t bytes = nextUploadPart((lods.indices.size() - m_uploadedIndices) * sizeof(uint32_t),
                                          m_uploadQueue->getPendingBytes(), m_uploadQueue->getBytesPerFrame());
    const auto count = static_cast<size_t>(bytes / sizeof(uint32_t));

    if (count == 0)
    {
      return false;
    }

    // Without memory for them the model draws whole
    if (!model->uploadLods(made, m_uploadedIndices, count, *m_uploadQueue))
    {
      return true;
    }

    m_uploadedIndices += count;

    return m_uploadedIndices == lods.indices.size();
  }

  void ModelLodBuilder::finishFirst()
  {
    const auto build = std::ranges::find(m_builds, m_finished.front().id, &Build::id);

    MadeLevels& made = m_finished.front().made;

    if (const std::shared_ptr<Model> model = build->model.lock())
    {
      // Nothing was made without memory for it, and it is not tried again
      model->settleSource(made);
      awaitCache(model);
    }

    m_trianglesInFlight -= build->triangles;
    m_builds.erase(build);

    freeLater(std::move(made));

    m_finished.pop_front();
    m_uploadedIndices = 0;
  }

} // namespace vke
