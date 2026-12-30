#include "ModelStreamer.h"
#include "components/uploadQueue/UploadQueue.h"
#include "utilities/UploadSchedule.h"
#include <algorithm>
#include <exception>
#include <iostream>
#include <limits>
#include <new>
#include <utility>

namespace vke {

  namespace {

    // The most bytes of geometry read and not yet uploaded, unless there is only one model's. A job that makes the levels
    // again takes more while it does.
    constexpr uint64_t maxLoadedBytes = 256ull * 1024 * 1024;

    // With the levels of textures, which are missed as much
    constexpr int jobPriority = std::numeric_limits<int>::min() + 1;

    [[nodiscard]] size_t maxReading(const JobPool& pool)
    {
      return std::max<size_t>(pool.workerCount() / 2, 1);
    }

    // Leaves packed empty when the job was cancelled, or returns why it is. The model stays as it is then.
    [[nodiscard]] ResidentLevelsStatus tryLoad(const ModelSource& source,
                                               const std::vector<ModelLevel>& levels,
                                               const uint32_t finest,
                                               const CancellationToken& cancellation,
                                               PackedModel& packed)
    {
      ResidentLevelsStatus failure = ResidentLevelsStatus::sourceFailed;

      try
      {
        packed = loadPackedModel(source, levels, finest, cancellation);

        return ResidentLevelsStatus::complete;
      }
      catch (const std::bad_alloc&)
      {
        std::cerr << "No memory to read a model's levels of detail" << std::endl;
        failure = ResidentLevelsStatus::outOfMemory;
      }
      catch (const std::exception& e)
      {
        std::cerr << "Reading a model's levels of detail failed: " << e.what() << std::endl;
      }

      return failure;
    }

  } // namespace

  ModelStreamer::ModelStreamer(std::weak_ptr<JobPool> jobPool,
                               std::shared_ptr<UploadQueue> uploadQueue)
    : m_jobPool(std::move(jobPool)),
      m_uploadQueue(std::move(uploadQueue)),
      m_results(std::make_shared<CompletionQueue<Result>>()),
      m_loadedBytes(std::make_shared<ByteShare::Total>(0))
  {
  }

  ModelStreamer::~ModelStreamer()
  {
    cancel();
  }

  void ModelStreamer::setFinestLevel(const std::shared_ptr<Model>& model,
                                     const uint32_t finest)
  {
    const uint32_t target = std::min(finest, floorLevel(model->m_levels));

    if (model->getResidentLevelsStatus() == ResidentLevelsStatus::changing)
    {
      Change* const change = findChange(model->m_changeId);

      if (change != nullptr && retarget(*change, *model, target))
      {
        return;
      }

      model->dropChange();

      if (change != nullptr)
      {
        end(*change);
      }
    }

    if (target == model->getFinestResidentLevel())
    {
      model->m_residentLevelsStatus = ResidentLevelsStatus::complete;
      return;
    }

    addChange(model, target);
  }

  ResidentLevelsStatus ModelStreamer::shrinkNow(const std::shared_ptr<Model>& model,
                                                const uint32_t finest,
                                                const vk::CommandPool commandPool)
  {
    if (model->getResidentLevelsStatus() == ResidentLevelsStatus::changing)
    {
      model->dropChange();
      model->m_residentLevelsStatus = ResidentLevelsStatus::complete;

      if (Change* const change = findChange(model->m_changeId))
      {
        end(*change);
      }
    }

    const uint32_t floor = floorLevel(model->m_levels);
    const uint32_t first = std::min(finest, floor);
    PackedModel packed;

    if (first <= model->getFinestResidentLevel())
    {
      return ResidentLevelsStatus::complete;
    }

    if (const ResidentLevelsStatus loaded = tryLoad(model->getSource(), model->m_levels, first, {}, packed);
        loaded != ResidentLevelsStatus::complete)
    {
      return loaded;
    }

    for (uint32_t level = first; level <= floor; ++level)
    {
      trimPackedModel(packed, model->m_levels, level);

      if (model->changeNow(packed, commandPool))
      {
        model->m_residentLevelsStatus = ResidentLevelsStatus::complete;

        return ResidentLevelsStatus::complete;
      }
    }

    return ResidentLevelsStatus::outOfMemory;
  }

  ModelStreamer::Change* ModelStreamer::findChange(const uint64_t id)
  {
    const auto change = std::ranges::lower_bound(m_changes, id, {}, &Change::id);

    return change != m_changes.end() && change->id == id && change->stage != Stage::done ? &*change : nullptr;
  }

  void ModelStreamer::addChange(const std::shared_ptr<Model>& model,
                                const uint32_t target)
  {
    model->m_residentLevelsStatus = ResidentLevelsStatus::changing;
    model->m_changeId = ++m_nextId;

    m_changes.push_back({
      .id = m_nextId,
      .model = model,
      .target = target,
      .underWay = target,
      .shrinks = target > model->getFinestResidentLevel()
    });
  }

  bool ModelStreamer::retarget(Change& change,
                               const Model& model,
                               const uint32_t target)
  {
    const bool begun = change.stage != Stage::waiting;

    if (!leadsTo(model.getFinestResidentLevel(), change.underWay, target, begun))
    {
      return false;
    }

    change.underWay = begun ? change.underWay : target;
    change.target = target;

    return true;
  }

  void ModelStreamer::update()
  {
    if (m_changes.empty() && m_reading == 0)
    {
      return;
    }

    m_shrinkGate.beginFrame();
    m_buildBudget.beginFrame();

    finishUploads();

    takeResults();

    // What gives memory back goes first
    upload(true);
    upload(false);

    if (const std::shared_ptr<JobPool> pool = m_jobPool.lock())
    {
      startReading(*pool, true);
      startReading(*pool, false);
    }

    std::erase_if(m_changes, [](const Change& change) { return change.stage == Stage::done; });
  }

  void ModelStreamer::cancel() const
  {
    // What ended was cancelled when it did
    for (const Change& change : m_changes)
    {
      change.cancellation.cancel();
    }
  }

  void ModelStreamer::finishUploads()
  {
    for (Change& change : m_changes)
    {
      const std::shared_ptr<Model> model = change.model.lock();

      if (!model)
      {
        end(change);
      }
      else if (change.stage == Stage::finishing && model->isChangeReady(*m_uploadQueue))
      {
        finishChange(change, *model);
      }
    }
  }

  void ModelStreamer::finishChange(Change& change,
                                   Model& model)
  {
    model.finishChange();

    if (change.underWay == change.target)
    {
      end(change, model, ResidentLevelsStatus::complete);
      return;
    }

    // Something else was asked for meanwhile, further the same way
    change.underWay = change.target;
    change.stage = Stage::waiting;
  }

  void ModelStreamer::takeResults()
  {
    m_results->drain([this](Result& result) {
      --m_reading;

      Change* const change = findChange(result.id);
      const std::shared_ptr<Model> model = change != nullptr ? change->model.lock() : nullptr;

      if (!model)
      {
        discard(result.loaded);
      }
      else if (result.loaded.packed.vertices.empty())
      {
        end(*change, *model, result.failure);
      }
      else
      {
        change->loaded = std::move(result.loaded);
        change->stage = Stage::uploading;
      }
    });
  }

  void ModelStreamer::upload(const bool shrinking)
  {
    for (Change& change : m_changes)
    {
      const bool wanted = change.stage == Stage::uploading && change.shrinks == shrinking;
      const std::shared_ptr<Model> model = wanted ? change.model.lock() : nullptr;

      if (model && !uploadPart(change, *model))
      {
        return;
      }
    }
  }

  bool ModelStreamer::uploadPart(Change& change,
                                 Model& model)
  {
    const PackedModel& packed = change.loaded.packed;
    const uint64_t size = packedBytes(model.m_levels, packed.finest);

    // The others may have more to upload
    if (change.shrinks && !m_shrinkGate.allows(model.m_change.has_value(), size))
    {
      return true;
    }

    // What the queue already holds goes first. The staging buffers are made and written here, so this bounds the
    // frame's work too. Asked first, so that no buffers are made before there is anything to put in them.
    const uint64_t bytes = nextUploadPart(model.getChangeBytesLeft(packed), m_uploadQueue->getPendingBytes(),
                                          m_uploadQueue->getBytesPerFrame());

    if (bytes < sizeof(uint32_t))
    {
      return false;
    }

    const bool last = bytes == model.getChangeBytesLeft(packed);

    // The acceleration structure is built with the last part, on a device that has one
    const uint32_t built = last && model.getVertexBufferAddress() != 0 ? model.m_levels[packed.finest].indexCount / 3 : 0;

    if (built > 0 && !m_buildBudget.allows(built))
    {
      return true;
    }

    if (!pushPart(change, model, bytes))
    {
      refuse(change, model, size);
    }
    else if (last)
    {
      m_buildBudget.take(built);
      completeUpload(change);
    }

    return true;
  }

  bool ModelStreamer::pushPart(const Change& change,
                               Model& model,
                               const uint64_t bytes)
  {
    const PackedModel& packed = change.loaded.packed;

    return (model.m_change || model.beginChange(packed)) && model.uploadChange(packed, bytes, *m_uploadQueue);
  }

  void ModelStreamer::completeUpload(Change& change)
  {
    change.stage = Stage::finishing;
    discard(change.loaded);

    if (change.shrinks)
    {
      m_shrinkGate.complete();
    }
  }

  void ModelStreamer::refuse(Change& change,
                             Model& model,
                             const uint64_t bytes)
  {
    if (change.shrinks)
    {
      // It keeps what it read, and starts over with the buffers
      m_shrinkGate.refuse(bytes);
      return;
    }

    end(change, model, ResidentLevelsStatus::outOfMemory);
  }

  void ModelStreamer::startReading(JobPool& pool,
                                   const bool shrinking)
  {
    for (Change& change : m_changes)
    {
      const bool wanted = change.stage == Stage::waiting && change.shrinks == shrinking;
      const std::shared_ptr<Model> model = wanted ? change.model.lock() : nullptr;

      if (!model)
      {
        continue;
      }

      const uint64_t bytes = packedBytes(model->m_levels, change.underWay);

      if (m_reading >= maxReading(pool) || !fitsBeside(*m_loadedBytes, bytes, maxLoadedBytes))
      {
        return;
      }

      submitRead(pool, *model, change, bytes);
    }
  }

  void ModelStreamer::submitRead(JobPool& pool,
                                 const Model& model,
                                 Change& change,
                                 const uint64_t bytes)
  {
    // The pool drops a job it was told is cancelled without running it, so the job checks the token itself: every one
    // that runs reports a result, which is what makes room for the next
    pool.submit(Job([id = change.id, source = model.getSource(), levels = model.m_levels, finest = change.underWay,
                     cancellation = change.cancellation, results = m_results,
                     share = ByteShare(m_loadedBytes, bytes)]() mutable {
      Result result;
      result.id = id;
      result.loaded.share = std::move(share);
      result.failure = tryLoad(source, levels, finest, cancellation, result.loaded.packed);

      results->push(std::move(result));
    }), jobPriority);

    change.stage = Stage::reading;
    ++m_reading;
  }

  void ModelStreamer::end(Change& change) const
  {
    change.cancellation.cancel();
    change.stage = Stage::done;
    discard(change.loaded);
  }

  void ModelStreamer::end(Change& change,
                          Model& model,
                          const ResidentLevelsStatus status) const
  {
    end(change);

    model.m_residentLevelsStatus = status;
  }

  void ModelStreamer::discard(Loaded& loaded) const
  {
    if (loaded.packed.vertices.empty())
    {
      return;
    }

    if (const std::shared_ptr<JobPool> pool = m_jobPool.lock())
    {
      pool->submit(Job([freed = std::move(loaded)] {}), jobPriority);
    }
  }

} // namespace vke
