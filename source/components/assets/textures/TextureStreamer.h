#ifndef VKE_TEXTURESTREAMER_H
#define VKE_TEXTURESTREAMER_H

#include "MipChain.h"
#include "MipStreaming.h"
#include "Texture2D.h"
#include "components/logicalDevice/MemoryRetry.h"
#include "utilities/CompletionQueue.h"
#include "utilities/JobPool.h"
#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

namespace vke {

  class UploadQueue;

  // Changes how many of a texture's mip levels the GPU holds, without waiting for anything: finer levels are read from
  // the texture's source on the job pool and copied through the upload queue, and the levels the texture keeps are
  // copied on the GPU. A texture that awaits compression gets a compressed image with the first change that reads its
  // source, also with one for as many levels as it has; one for fewer is done at once with what it holds. It decides
  // nothing itself. Frame thread only. A job knows the source and the results queue, never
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
    // what it did until all of them are there, frames later. Texture2D::getResidentMipsStatus says how it went. A new
    // request changes one under way, whose decoded image and finished levels it uses where they lead to it.
    void setResidentMips(const std::shared_ptr<Texture2D>& texture,
                         uint32_t mipLevels);

    // The same for no more levels than the texture has, before it returns: waits for the GPU, and is for between frames
    // only. Ends a change under way. Takes fewer levels, down to the floor, where there is no memory for so many. Returns
    // false, with the texture as it was, when there is none at all or the interface shows it.
    bool shrinkNow(const std::shared_ptr<Texture2D>& texture,
                   uint32_t mipLevels,
                   vk::CommandPool commandPool);

    // Once per frame, after the upload queue's beginFrame and before anything is recorded. Adds the textures that have
    // another image now to replaced, since the descriptors of them have to be written again.
    void update(std::vector<std::shared_ptr<Texture2D>>& replaced);

    // Makes the jobs skip what they have not begun of decoding the image and making each level. For the engine's
    // teardown, which waits for them.
    void cancel() const;

  private:
    // Destroyed before what it takes of the total is given back
    struct DecodedImage {
      ByteShare share;
      MipChain chain;
    };

    struct Result {
      uint64_t id = 0;
      DecodedImage decoded;
      // Why the chain is empty, unless the job was cancelled
      ResidentMipsStatus failure = ResidentMipsStatus::sourceFailed;
    };

    enum class Stage : uint8_t {
      // For a job to read the source, for a change that reads it
      waiting,
      reading,
      // What the new image needs is in decoded
      uploading,
      // The last part is enqueued
      finishing,
      done
    };

    struct Change {
      uint64_t id = 0;
      std::weak_ptr<Texture2D> texture;
      // What was asked for last
      uint32_t target = 0;
      // Needs levels from the source (needsSource)
      bool reads = false;
      // The levels of the image being filled, 0 without one. When it is done and target is another, the next follows.
      uint32_t underWay = 0;
      Stage stage = Stage::waiting;
      // Kept until all of target is enqueued, or all of it that it has. What it lacks of target is read after that.
      DecodedImage decoded;
      CancellationToken cancellation;
    };

    // What makes a texture smaller exists beside the image it replaces until that one is destroyed
    struct Shrunk {
      std::weak_ptr<const void> replaced;
      uint64_t bytes = 0;
    };

    std::weak_ptr<JobPool> m_jobPool;
    std::shared_ptr<UploadQueue> m_uploadQueue;
    uint32_t m_maxDimension;

    // Shared with the jobs, which may outlive this
    std::shared_ptr<CompletionQueue<Result>> m_results;

    // Of all decoded images wherever they are: with a job that reads or frees them, in the results or in a change
    std::shared_ptr<ByteShare::Total> m_decodedBytes;

    uint64_t m_nextId = 0;

    // By ascending id, which is the order they were asked for
    std::vector<Change> m_changes;

    std::vector<Shrunk> m_shrunk;

    MemoryRetry m_shrinkRetry;

    // By shrinkNow since the last update
    std::vector<std::shared_ptr<Texture2D>> m_shrunkNow;

    // Jobs whose results have not arrived, those of changes that are gone too
    size_t m_reading = 0;

    // Whether the levels the texture holds are not enough for a change to target: when it has fewer, or as many and they
    // are to be compressed
    [[nodiscard]] static bool needsSource(const Texture2D& texture,
                                          uint32_t target);

    // Null when there is none under way
    [[nodiscard]] Change* findChange(uint64_t id);

    void addChange(const std::shared_ptr<Texture2D>& texture,
                   uint32_t target);

    // Points a change under way at another target. Returns false when nothing of it is of use for that.
    [[nodiscard]] static bool retarget(Change& change,
                                       Texture2D& texture,
                                       uint32_t target);

    // Shows the images whose uploads are complete, and forgets the changes of released textures
    void finishUploads(std::vector<std::shared_ptr<Texture2D>>& replaced);

    void finishImage(Change& change,
                     Texture2D& texture);

    void takeResults();

    // Begins changes to fewer levels, which need no data, as far as the memory they take before they give any back
    // allows
    void shrink();

    [[nodiscard]] static bool isWaitingToShrink(const Change& change);

    // Beside the bytes that such changes have in flight. Returns false when there was no memory for one.
    [[nodiscard]] bool beginShrinks(uint64_t inFlight);

    // Returns false when there was no memory for it
    [[nodiscard]] bool beginShrink(Change& change,
                                   Texture2D& texture) const;

    [[nodiscard]] uint64_t shrinkBytesInFlight();

    void upload();

    // Returns whether the frame has room for more
    bool uploadPart(Change& change,
                    Texture2D& texture);

    // Those that gain levels go before those that are only compressed
    void startReading();

    // Of the changes that wait and whose texture gains levels or does not. Returns whether there may be room for more.
    bool startReading(JobPool& pool,
                      bool gaining);

    // Whether the next chain fits beside those in memory
    [[nodiscard]] bool canRead(const JobPool& pool,
                               uint64_t bytes) const;

    void submitRead(JobPool& pool,
                    const Texture2D& texture,
                    Change& change);

    // Ends a change, whatever its stage
    void end(Change& change) const;

    // The same, telling the texture how it went
    void end(Change& change,
             Texture2D& texture,
             ResidentMipsStatus status) const;

    // On a worker: giving back tens of megabytes takes milliseconds
    void free(DecodedImage& decoded) const;

    void eraseDone();
  };

} // namespace vke

#endif //VKE_TEXTURESTREAMER_H
