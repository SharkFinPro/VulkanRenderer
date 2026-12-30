#include "TextureStreamer.h"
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

    // The most bytes of decoded images in memory at once, unless there is only one
    constexpr uint64_t maxDecodedBytes = 256ull * 1024 * 1024;

    // The most bytes of images for fewer levels whose predecessors are not destroyed yet, unless there is only one
    constexpr uint64_t maxShrinkBytes = 64ull * 1024 * 1024;

    // Behind the chunks of a volume surface, which are missing while a texture is only blurred, and before the levels of
    // detail of models, which are not missed at all
    constexpr int jobPriority = std::numeric_limits<int>::min() + 1;

    [[nodiscard]] size_t maxReading(const JobPool& pool)
    {
      return std::max<size_t>(pool.workerCount() / 2, 1);
    }

    [[nodiscard]] uint64_t tailBytes(const Texture2D& texture,
                                     const uint32_t mipLevels)
    {
      const vk::Extent2D extent = texture.getExtent();

      return mipTailBytes(extent.width, extent.height, mipLevels);
    }

    // How many levels a texture can have with those of the chain, which may lack the finest when the cache had it
    [[nodiscard]] uint32_t reachableLevels(const MipChain& chain)
    {
      return chain.getLevelCount() - chain.getFinestLevel();
    }

    // Leaves chain empty when the job was cancelled, or returns why there is none. The texture stays as it is then.
    [[nodiscard]] ResidentMipsStatus tryLoad(const TextureSource& source,
                                             const uint32_t maxDimension,
                                             const MipsNeeded& needed,
                                             const CancellationToken& cancellation,
                                             MipChain& chain)
    {
      ResidentMipsStatus failure = ResidentMipsStatus::sourceFailed;

      try
      {
        chain = loadMipChain(source, maxDimension, Texture2D::getEncoding(),
                             { .cancellation = &cancellation, .needed = needed });

        return ResidentMipsStatus::complete;
      }
      catch (const std::bad_alloc&)
      {
        std::cerr << "No memory to read the mip levels of " << source.path << std::endl;
        failure = ResidentMipsStatus::outOfMemory;
      }
      catch (const std::exception& e)
      {
        std::cerr << "Reading a texture's mip levels failed: " << e.what() << std::endl;
      }

      return failure;
    }

  } // namespace

  TextureStreamer::TextureStreamer(std::weak_ptr<JobPool> jobPool,
                                   std::shared_ptr<UploadQueue> uploadQueue,
                                   const uint32_t maxDimension)
    : m_jobPool(std::move(jobPool)),
      m_uploadQueue(std::move(uploadQueue)),
      m_maxDimension(maxDimension),
      m_results(std::make_shared<CompletionQueue<Result>>()),
      m_decodedBytes(std::make_shared<ByteShare::Total>(0)),
      // From the frames retired resources take to go, to about a second
      m_shrinkRetry(4, 64)
  {
  }

  TextureStreamer::~TextureStreamer()
  {
    cancel();
  }

  void TextureStreamer::setResidentMips(const std::shared_ptr<Texture2D>& texture,
                                        const uint32_t mipLevels)
  {
    const uint32_t target = std::clamp(mipLevels, texture->getFloorMipLevels(), texture->getMipLevels());

    if (texture->getResidentMipsStatus() == ResidentMipsStatus::changing)
    {
      Change* const change = findChange(texture->m_changeId);

      if (change != nullptr && retarget(*change, *texture, target))
      {
        return;
      }

      texture->dropChange();

      if (change != nullptr)
      {
        end(*change);
      }
    }

    if (target == texture->getResidentMipLevels())
    {
      texture->m_residentMipsStatus = ResidentMipsStatus::complete;
      return;
    }

    addChange(texture, target);
  }

  bool TextureStreamer::shrinkNow(const std::shared_ptr<Texture2D>& texture,
                                  const uint32_t mipLevels,
                                  const vk::CommandPool commandPool)
  {
    if (texture->getResidentMipsStatus() == ResidentMipsStatus::changing)
    {
      texture->dropChange();
      texture->m_residentMipsStatus = ResidentMipsStatus::complete;

      if (Change* const change = findChange(texture->m_changeId))
      {
        end(*change);
      }
    }

    if (mipLevels >= texture->getResidentMipLevels() || texture->isInImGui())
    {
      return false;
    }

    for (uint32_t levels = std::max(mipLevels, texture->getFloorMipLevels()); levels >= texture->getFloorMipLevels();
         --levels)
    {
      if (texture->shrinkNow(levels, commandPool))
      {
        texture->m_residentMipsStatus = ResidentMipsStatus::complete;
        m_shrunkNow.push_back(texture);

        return true;
      }
    }

    return false;
  }

  TextureStreamer::Change* TextureStreamer::findChange(const uint64_t id)
  {
    const auto change = std::ranges::lower_bound(m_changes, id, {}, &Change::id);

    return change != m_changes.end() && change->id == id && change->stage != Stage::done ? &*change : nullptr;
  }

  void TextureStreamer::addChange(const std::shared_ptr<Texture2D>& texture,
                                  const uint32_t target)
  {
    const bool finer = target > texture->getResidentMipLevels();

    texture->m_residentMipsStatus = ResidentMipsStatus::changing;
    texture->m_changeId = ++m_nextId;

    m_changes.push_back({
      .id = m_nextId,
      .texture = texture,
      .target = target,
      .finer = finer,
      .stage = finer ? Stage::waiting : Stage::uploading
    });
  }

  bool TextureStreamer::retarget(Change& change,
                                 Texture2D& texture,
                                 const uint32_t target)
  {
    const uint32_t resident = texture.getResidentMipLevels();

    if (target == resident || (target > resident) != change.finer)
    {
      return false;
    }

    change.target = target;

    // All of an image that gains levels is on its way already, and its decoded image may be gone
    const bool finish = change.underWay == 0 || isOnTheWay(resident, change.underWay, target) ||
                        (change.finer && change.stage == Stage::finishing);

    if (!finish)
    {
      texture.dropChange();
      change.underWay = 0;
      change.stage = Stage::uploading;
    }

    return true;
  }

  void TextureStreamer::update(std::vector<std::shared_ptr<Texture2D>>& replaced)
  {
    replaced.insert(replaced.end(), m_shrunkNow.begin(), m_shrunkNow.end());
    m_shrunkNow.clear();

    if (m_changes.empty() && m_reading == 0)
    {
      return;
    }

    finishUploads(replaced);

    takeResults();

    shrink();

    upload();

    startReading();

    eraseDone();
  }

  void TextureStreamer::cancel() const
  {
    // What ended was cancelled when it did
    for (const Change& change : m_changes)
    {
      change.cancellation.cancel();
    }
  }

  void TextureStreamer::finishUploads(std::vector<std::shared_ptr<Texture2D>>& replaced)
  {
    for (Change& change : m_changes)
    {
      const std::shared_ptr<Texture2D> texture = change.texture.lock();

      if (!texture)
      {
        end(change);
      }
      else if (change.stage == Stage::finishing && texture->isChangeReady())
      {
        finishImage(change, *texture);
        replaced.push_back(texture);
      }
    }
  }

  void TextureStreamer::finishImage(Change& change,
                                    Texture2D& texture)
  {
    std::weak_ptr<const void> replacedImage = texture.finishChange();
    const uint32_t resident = texture.getResidentMipLevels();

    if (!change.finer)
    {
      m_shrunk.push_back({ .replaced = std::move(replacedImage), .bytes = tailBytes(texture, resident) });
    }

    change.underWay = 0;

    if (resident == change.target)
    {
      end(change, texture, ResidentMipsStatus::complete);
      return;
    }

    // Something else was asked for meanwhile
    change.finer = change.target > resident;
    change.stage = change.finer && change.decoded.chain.empty() ? Stage::waiting : Stage::uploading;

    if (!change.finer)
    {
      free(change.decoded);
    }
  }

  void TextureStreamer::takeResults()
  {
    m_results->drain([this](Result& result) {
      --m_reading;

      Change* const change = findChange(result.id);
      const std::shared_ptr<Texture2D> texture = change != nullptr ? change->texture.lock() : nullptr;

      if (!texture)
      {
        free(result.decoded);
      }
      else if (result.decoded.chain.empty())
      {
        end(*change, *texture, result.failure);
      }
      else
      {
        change->decoded = std::move(result.decoded);
        change->stage = Stage::uploading;
      }
    });
  }

  bool TextureStreamer::isWaitingToShrink(const Change& change)
  {
    return !change.finer && change.stage == Stage::uploading;
  }

  void TextureStreamer::shrink()
  {
    // The budget says nothing of whether there is memory for something this small, so only the wait counts
    if (std::ranges::none_of(m_changes, isWaitingToShrink) || !m_shrinkRetry.isDue(0))
    {
      return;
    }

    if (beginShrinks(shrinkBytesInFlight()))
    {
      m_shrinkRetry.succeed();
    }
    else
    {
      m_shrinkRetry.fail(0);
    }
  }

  bool TextureStreamer::beginShrinks(uint64_t inFlight)
  {
    uint64_t refused = std::numeric_limits<uint64_t>::max();

    for (Change& change : m_changes)
    {
      const std::shared_ptr<Texture2D> texture = isWaitingToShrink(change) ? change.texture.lock() : nullptr;
      const uint64_t bytes = texture ? tailBytes(*texture, change.target) : 0;

      // One that is smaller than what there was no memory for may still find some, and give back more
      if (!texture || bytes >= refused || !fitsBeside(inFlight, bytes, maxShrinkBytes))
      {
        continue;
      }

      if (beginShrink(change, *texture))
      {
        inFlight += bytes;
      }
      else
      {
        refused = bytes;
      }
    }

    return refused == std::numeric_limits<uint64_t>::max();
  }

  bool TextureStreamer::beginShrink(Change& change,
                                    Texture2D& texture) const
  {
    if (!texture.beginChange(change.target) || !texture.uploadChange({}, 0, *m_uploadQueue))
    {
      return false;
    }

    change.underWay = change.target;
    change.stage = Stage::finishing;

    return true;
  }

  uint64_t TextureStreamer::shrinkBytesInFlight()
  {
    std::erase_if(m_shrunk, [](const Shrunk& shrunk) { return shrunk.replaced.expired(); });

    uint64_t bytes = 0;

    for (const Shrunk& shrunk : m_shrunk)
    {
      bytes += shrunk.bytes;
    }

    for (const Change& change : m_changes)
    {
      const std::shared_ptr<Texture2D> texture = !change.finer && change.underWay > 0 ? change.texture.lock() : nullptr;

      bytes += texture ? tailBytes(*texture, change.underWay) : 0;
    }

    return bytes;
  }

  void TextureStreamer::upload()
  {
    for (Change& change : m_changes)
    {
      if (!change.finer || change.stage != Stage::uploading)
      {
        continue;
      }

      const std::shared_ptr<Texture2D> texture = change.texture.lock();

      if (texture && !uploadPart(change, *texture))
      {
        return;
      }
    }
  }

  bool TextureStreamer::uploadPart(Change& change,
                                   Texture2D& texture)
  {
    // Asked first, so that the image is not made before there is anything to put in it
    if (nextUploadPart(s_minUploadPart, m_uploadQueue->getPendingBytes(), m_uploadQueue->getBytesPerFrame()) == 0)
    {
      return false;
    }

    // More than was asked for when the cache was read may be asked for by now. What there is of it comes first, or
    // requests that keep growing would get nowhere.
    const uint32_t reachable = reachableLevels(change.decoded.chain);

    if (change.underWay == 0)
    {
      const uint32_t levels = std::min(change.target, reachable);

      if (!texture.beginChange(levels))
      {
        end(change, texture, ResidentMipsStatus::outOfMemory);
        return true;
      }

      change.underWay = levels;
    }

    // What the queue already holds goes first. The staging buffers are made and written here, so this bounds the
    // frame's work too.
    const uint64_t bytes = nextUploadPart(texture.getChangeBytesLeft(), m_uploadQueue->getPendingBytes(),
                                          m_uploadQueue->getBytesPerFrame());

    if (!texture.uploadChange(change.decoded.chain, bytes, *m_uploadQueue))
    {
      end(change, texture, ResidentMipsStatus::outOfMemory);
    }
    else if (texture.getChangeBytesLeft() == 0)
    {
      change.stage = Stage::finishing;

      if (change.underWay == change.target || change.underWay == reachable)
      {
        free(change.decoded);
      }
    }

    return true;
  }

  void TextureStreamer::startReading()
  {
    const std::shared_ptr<JobPool> pool = m_jobPool.lock();

    if (!pool)
    {
      return;
    }

    for (Change& change : m_changes)
    {
      const std::shared_ptr<Texture2D> texture = change.stage == Stage::waiting ? change.texture.lock() : nullptr;

      if (!texture)
      {
        continue;
      }

      if (!canRead(*pool, tailBytes(*texture, texture->getMipLevels())))
      {
        return;
      }

      submitRead(*pool, *texture, change);
    }
  }

  bool TextureStreamer::canRead(const JobPool& pool,
                                const uint64_t bytes) const
  {
    return m_reading < maxReading(pool) && fitsBeside(*m_decodedBytes, bytes, maxDecodedBytes);
  }

  void TextureStreamer::submitRead(JobPool& pool,
                                   const Texture2D& texture,
                                   Change& change)
  {
    ByteShare share(m_decodedBytes, tailBytes(texture, texture.getMipLevels()));

    // The pool drops a job it was told is cancelled without running it, so the job checks the token itself: every one
    // that runs reports a result, which is what makes room for the next
    pool.submit(Job([id = change.id, source = texture.getSource(), maxDimension = m_maxDimension,
                     needed = MipsNeeded { .levels = change.target, .resident = texture.getResidentMipLevels() },
                     cancellation = change.cancellation, results = m_results, share = std::move(share)]() mutable {
      Result result;
      result.id = id;
      result.decoded.share = std::move(share);
      result.failure = tryLoad(source, maxDimension, needed, cancellation, result.decoded.chain);

      if (!result.decoded.chain.empty())
      {
        result.decoded.share.shrink(result.decoded.chain.byteCount());
      }

      results->push(std::move(result));
    }), jobPriority);

    change.stage = Stage::reading;
    ++m_reading;
  }

  void TextureStreamer::end(Change& change) const
  {
    change.cancellation.cancel();
    change.stage = Stage::done;
    free(change.decoded);
  }

  void TextureStreamer::end(Change& change,
                            Texture2D& texture,
                            const ResidentMipsStatus status) const
  {
    end(change);

    texture.m_residentMipsStatus = status;
  }

  void TextureStreamer::free(DecodedImage& decoded) const
  {
    if (decoded.chain.empty())
    {
      return;
    }

    if (const std::shared_ptr<JobPool> pool = m_jobPool.lock())
    {
      pool->submit(Job([freed = std::move(decoded)] {}), jobPriority);
    }
  }

  void TextureStreamer::eraseDone()
  {
    std::erase_if(m_changes, [](const Change& change) { return change.stage == Stage::done; });
  }

} // namespace vke
