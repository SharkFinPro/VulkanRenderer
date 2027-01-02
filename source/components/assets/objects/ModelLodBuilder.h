#ifndef VKE_MODELLODBUILDER_H
#define VKE_MODELLODBUILDER_H

#include "ModelSource.h"
#include "utilities/CompletionQueue.h"
#include "utilities/JobPool.h"
#include <cstddef>
#include <cstdint>
#include <deque>
#include <memory>
#include <vector>

namespace vke {

  class Model;
  class UploadQueue;

  // Gives models their coarser levels of detail while they are drawn without: generated on the job pool, or read from
  // the derived data cache there, and uploaded through the upload queue. The model lets go of its geometry once the
  // cache has it, where it can (keepsGeometry). Frame thread only. A job holds the model's geometry and the results
  // queue, never the model, which the application may release at any time.
  class ModelLodBuilder {
  public:
    ModelLodBuilder(std::weak_ptr<JobPool> jobPool,
                    std::shared_ptr<UploadQueue> uploadQueue);

    // Cancels the jobs that still run
    ~ModelLodBuilder();

    ModelLodBuilder(const ModelLodBuilder&) = delete;
    ModelLodBuilder& operator=(const ModelLodBuilder&) = delete;

    // Remembers a new model for the next update, so that loading many before a frame does not share the CPU and memory
    // with the first ones' jobs. Nothing is made for one too small for levels, or that has them already.
    void add(const std::shared_ptr<Model>& model);

    // Off by default. While off no model is started on, but the ones added are remembered for when it is turned on.
    void setEnabled(bool enabled);

    [[nodiscard]] bool isEnabled() const;

    // Once per frame: uploads finished levels, as much of them as the upload queue's budget for a frame has room for,
    // and starts further models
    void update();

    // Makes the jobs return early. For the engine's teardown, which waits for them.
    void cancel() const;

  private:
    // Empty when the job was cancelled or failed
    struct Result {
      uint64_t id = 0;
      MadeLevels made;
    };

    // Counted from the job's submission until its levels are uploaded or dropped, which bounds the memory in flight
    struct Build {
      uint64_t id = 0;
      std::weak_ptr<Model> model;
      CancellationToken cancellation;
      size_t triangles = 0;
    };

    // A model whose source keeps what the cache does not have yet
    struct Storing {
      std::weak_ptr<Model> model;
      std::shared_ptr<CacheReceipt> receipt;
    };

    std::weak_ptr<JobPool> m_jobPool;
    std::shared_ptr<UploadQueue> m_uploadQueue;

    // Shared with the jobs, which may outlive this
    std::shared_ptr<CompletionQueue<Result>> m_results;

    bool m_enabled = false;
    uint64_t m_nextId = 0;

    std::deque<std::weak_ptr<Model>> m_waiting;
    size_t m_waitingPruneThreshold = 64;

    std::vector<Build> m_builds;
    size_t m_trianglesInFlight = 0;

    // Finished and waiting for their share of a frame's uploads, and how many indices of the first one had theirs
    std::deque<Result> m_finished;
    size_t m_uploadedIndices = 0;

    std::vector<Storing> m_storing;

    // Has the model let go of what the cache stores once it did
    void awaitCache(const std::shared_ptr<Model>& model);

    void releaseStored();

    // Frees something on a worker: giving back tens of megabytes takes milliseconds
    template <typename T>
    void freeLater(T freed) const;

    void startBuilds();

    void startBuild(JobPool& pool,
                    const std::shared_ptr<Model>& model);

    void cancelReleased() const;

    void uploadFinished();

    // Uploads what the frame has room for of the first finished model's levels. Returns whether that was the rest, or
    // there is nothing to upload: no levels, no memory or no model any more.
    [[nodiscard]] bool uploadFirst();

    void finishFirst();
  };

} // namespace vke

#endif //VKE_MODELLODBUILDER_H
