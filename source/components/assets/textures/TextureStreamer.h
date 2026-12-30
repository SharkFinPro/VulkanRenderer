#ifndef VKE_TEXTURESTREAMER_H
#define VKE_TEXTURESTREAMER_H

#include "MipChain.h"
#include "utilities/CompletionQueue.h"
#include "utilities/JobPool.h"
#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

namespace vke {

  class Texture2D;
  class UploadQueue;

  // Changes how many of a texture's mip levels the GPU holds, without waiting for anything: finer levels are read from
  // the texture's source on the job pool and copied through the upload queue, and the levels the texture keeps are
  // copied on the GPU. It decides nothing itself. Frame thread only. A job knows the source and the results queue, never
  // the texture, which the application may release at any time.
  class TextureStreamer {
  public:
    TextureStreamer(std::weak_ptr<JobPool> jobPool,
                    std::shared_ptr<UploadQueue> uploadQueue,
                    uint32_t maxDimension);

    // Cancels the jobs that still run
    ~TextureStreamer();

    TextureStreamer(const TextureStreamer&) = delete;
    TextureStreamer& operator=(const TextureStreamer&) = delete;

    // Asks for the coarsest mipLevels levels, held to between the texture's floor and its whole chain. The texture shows
    // what it did until all of them are there, frames later, and for good when the source cannot be read or there is no
    // memory: nothing is tried again. A new request takes the place of one still under way. Returns false, and changes
    // nothing, for fewer levels than a texture ImGui may show has.
    bool setResidentMips(const std::shared_ptr<Texture2D>& texture,
                         uint32_t mipLevels);

    // Whether a request for the texture is still under way
    [[nodiscard]] bool isChanging(const Texture2D& texture) const;

    // Once per frame, after the upload queue's beginFrame and before anything is recorded. Returns whether a texture
    // has another image now, so that the descriptors of it have to be written again.
    [[nodiscard]] bool update();

    // Makes the jobs return early. For the engine's teardown, which waits for them.
    void cancel() const;

  private:
    // The chain is empty when the job was cancelled or failed
    struct Result {
      uint64_t id = 0;
      MipChain chain;
    };

    enum class Stage : uint8_t {
      // For a job to read the source
      waiting,
      reading,
      // Its levels, if it needs any, are in chain
      uploading,
      // The last part is enqueued, and chain is empty again
      finishing,
      done
    };

    struct Change {
      uint64_t id = 0;
      std::weak_ptr<Texture2D> texture;
      uint32_t mipLevels = 0;
      Stage stage = Stage::waiting;
      MipChain chain;
      // The new image exists
      bool begun = false;
      // Memory of the decoded chain
      uint64_t bytes = 0;
      CancellationToken cancellation;
    };

    std::weak_ptr<JobPool> m_jobPool;
    std::shared_ptr<UploadQueue> m_uploadQueue;
    uint32_t m_maxDimension;

    // Shared with the jobs, which may outlive this
    std::shared_ptr<CompletionQueue<Result>> m_results;

    uint64_t m_nextId = 0;

    // In the order they were asked for
    std::vector<Change> m_changes;

    // Jobs whose results have not arrived, those of changes that are gone too
    size_t m_reading = 0;

    // Shows the images whose uploads are complete, and forgets the changes of released textures. Returns whether there
    // were any images.
    bool finishUploads();

    void takeResults();

    void upload();

    // Returns whether the frame has room for more
    bool uploadPart(Change& change,
                    Texture2D& texture);

    void startReading();

    // Whether the next chain fits beside those in memory
    [[nodiscard]] bool canRead(const JobPool& pool,
                               uint64_t bytes) const;

    void read(JobPool& pool,
              const Texture2D& texture,
              Change& change);

    // Ends a change, whatever its stage
    void end(Change& change) const;

    // On a worker: giving back tens of megabytes takes milliseconds
    void freeChain(MipChain& chain) const;

    void eraseDone();
  };

} // namespace vke

#endif //VKE_TEXTURESTREAMER_H
