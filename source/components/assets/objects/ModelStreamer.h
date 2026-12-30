#ifndef VKE_MODELSTREAMER_H
#define VKE_MODELSTREAMER_H

#include "Model.h"
#include "ModelSource.h"
#include "ModelStreaming.h"
#include "components/assets/textures/MipStreaming.h"
#include "utilities/CompletionQueue.h"
#include "utilities/JobPool.h"
#include <vulkan/vulkan.hpp>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

namespace vke {

  class UploadQueue;

  // Changes which of a model's levels of detail the GPU holds, without waiting for anything: the geometry is read or
  // made on the job pool, copied to new buffers through the upload queue, which builds the acceleration structure too,
  // and shown once all of it is there. TextureStreamer for models, except that fewer levels are read as well, since the
  // buffers of more do not hold them in the order fewer need. It decides nothing itself. Frame thread only. A job knows
  // the source and the results queue, never the model, which the application may release at any time.
  class ModelStreamer {
  public:
    ModelStreamer(std::weak_ptr<JobPool> jobPool,
                  std::shared_ptr<UploadQueue> uploadQueue);

    // Cancels the jobs that still run
    ~ModelStreamer();

    ModelStreamer(const ModelStreamer&) = delete;
    ModelStreamer& operator=(const ModelStreamer&) = delete;

    // Asks for the levels from finest on, of a model whose levels are known. The model shows what it did until all of
    // them are there, frames later. Model::getResidentLevelsStatus says how it went. A new request changes one under
    // way, which is still finished where it leads to it.
    void setFinestLevel(const std::shared_ptr<Model>& model,
                        uint32_t finest);

    // The same for fewer levels than the model has, before it returns: reads the geometry here, waits for the GPU, and
    // is for between frames only. Ends a change under way. Takes fewer levels, down to those that never leave, where
    // there is no memory for so many. Returns how it went: complete also when the model has no more than that already,
    // else it is as it was.
    ResidentLevelsStatus shrinkNow(const std::shared_ptr<Model>& model,
                                   uint32_t finest,
                                   vk::CommandPool commandPool);

    // Once per frame, after the upload queue's beginFrame and before anything is recorded
    void update();

    // Makes the jobs return early. For the engine's teardown, which waits for them.
    void cancel() const;

  private:
    // Destroyed before what it takes of the total is given back
    struct Loaded {
      ByteShare share;
      PackedModel packed;
    };

    struct Result {
      uint64_t id = 0;
      Loaded loaded;
      // Why it is empty, unless the job was cancelled
      ResidentLevelsStatus failure = ResidentLevelsStatus::sourceFailed;
    };

    enum class Stage : uint8_t {
      // For a job to read the geometry
      waiting,
      reading,
      // It is in loaded, on its way to the GPU
      uploading,
      // The last part is enqueued
      finishing,
      done
    };

    struct Change {
      uint64_t id = 0;
      std::weak_ptr<Model> model;
      // What was asked for last
      uint32_t target = 0;
      // What is read or uploaded. When it is done and target is another, that follows.
      uint32_t underWay = 0;
      // Fewer levels than are resident, which go first as they give memory back
      bool shrinks = false;
      Stage stage = Stage::waiting;
      Loaded loaded;
      CancellationToken cancellation;
    };

    std::weak_ptr<JobPool> m_jobPool;
    std::shared_ptr<UploadQueue> m_uploadQueue;

    // Shared with the jobs, which may outlive this
    std::shared_ptr<CompletionQueue<Result>> m_results;

    // Of all geometry read, wherever it is: with a job, in the results or in a change
    std::shared_ptr<ByteShare::Total> m_loadedBytes;

    uint64_t m_nextId = 0;

    // By ascending id, which is the order they were asked for
    std::vector<Change> m_changes;

    ShrinkGate m_shrinkGate;

    BuildBudget m_buildBudget;

    // Jobs whose results have not arrived, those of changes that are gone too
    size_t m_reading = 0;

    // Null when there is none under way
    [[nodiscard]] Change* findChange(uint64_t id);

    void addChange(const std::shared_ptr<Model>& model,
                   uint32_t target);

    // Points a change under way at another target. Returns false when nothing of it is of use for that.
    [[nodiscard]] static bool retarget(Change& change,
                                       const Model& model,
                                       uint32_t target);

    // Shows the buffers whose uploads are complete, and forgets the changes of released models
    void finishUploads();

    void finishChange(Change& change,
                      Model& model);

    void takeResults();

    // Of the changes to fewer levels, or of the others
    void upload(bool shrinking);

    // Returns whether the frame has room for more
    bool uploadPart(Change& change,
                    Model& model);

    // Has its buffers made if they are not, and uploads so many bytes of it. Returns false without memory for that.
    [[nodiscard]] bool pushPart(const Change& change,
                                Model& model,
                                uint64_t bytes);

    // There was no memory for the change, whose buffers take so many bytes
    void refuse(Change& change,
                Model& model,
                uint64_t bytes);

    // The last part is on its way
    void completeUpload(Change& change);

    void startReading(JobPool& pool,
                      bool shrinking);

    void submitRead(JobPool& pool,
                    const Model& model,
                    Change& change,
                    uint64_t bytes);

    // Ends a change, whatever its stage
    void end(Change& change) const;

    // The same, telling the model how it went
    void end(Change& change,
             Model& model,
             ResidentLevelsStatus status) const;

    // On a worker: giving back tens of megabytes takes milliseconds
    void discard(Loaded& loaded) const;
  };

} // namespace vke

#endif //VKE_MODELSTREAMER_H
