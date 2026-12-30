#include "TextureStreamer.h"
#include "Texture2D.h"
#include "components/uploadQueue/UploadQueue.h"
#include "utilities/UploadSchedule.h"
#include <algorithm>
#include <exception>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <utility>

namespace vke {

  namespace {

    // The most bytes of decoded images in memory at once, unless there is only one
    constexpr uint64_t maxDecodedBytes = 256ull * 1024 * 1024;

    // Behind the chunks of a volume surface, which are missing while a texture is only blurred, and before the levels of
    // detail of models, which are not missed at all
    constexpr int jobPriority = std::numeric_limits<int>::min() + 1;

    [[nodiscard]] size_t maxReading(const JobPool& pool)
    {
      return std::max<size_t>(pool.workerCount() / 2, 1);
    }

    [[nodiscard]] MipChain tryLoad(const TextureSource& source,
                                   const vk::Extent2D extent,
                                   const uint32_t maxDimension,
                                   const CancellationToken& cancellation)
    {
      if (cancellation.isCancelled())
      {
        return {};
      }

      try
      {
        MipChain chain = loadMipChain(source, maxDimension, Texture2D::getEncoding());

        if (chain.getWidth() != extent.width || chain.getHeight() != extent.height)
        {
          throw std::runtime_error("Image " + source.path + " no longer has the size it was loaded with");
        }

        return chain;
      }
      catch (const std::exception& e)
      {
        // The texture stays as it is
        std::cerr << "Reading a texture's mip levels failed: " << e.what() << std::endl;
      }

      return {};
    }

  } // namespace

  TextureStreamer::TextureStreamer(std::weak_ptr<JobPool> jobPool,
                                   std::shared_ptr<UploadQueue> uploadQueue,
                                   const uint32_t maxDimension)
    : m_jobPool(std::move(jobPool)),
      m_uploadQueue(std::move(uploadQueue)),
      m_maxDimension(maxDimension),
      m_results(std::make_shared<CompletionQueue<Result>>())
  {
  }

  TextureStreamer::~TextureStreamer()
  {
    cancel();
  }

  bool TextureStreamer::setResidentMips(const std::shared_ptr<Texture2D>& texture,
                                        const uint32_t mipLevels)
  {
    const uint32_t target = std::clamp(mipLevels, texture->getFloorMipLevels(), texture->getMipLevels());

    // An id of ImGui's may show the image longer than this could tell
    if (target < texture->getResidentMipLevels() && texture->isShownByImGui())
    {
      return false;
    }

    const auto current = std::ranges::find_if(m_changes, [&texture](const Change& change) {
      return change.texture.lock() == texture;
    });

    if (current != m_changes.end())
    {
      if (current->mipLevels == target)
      {
        return true;
      }

      texture->dropChange();
      end(*current);
      eraseDone();
    }

    if (target != texture->getResidentMipLevels())
    {
      const bool finer = target > texture->getResidentMipLevels();
      const vk::Extent2D extent = texture->getExtent();

      m_changes.push_back({
        .id = ++m_nextId,
        .texture = texture,
        .mipLevels = target,
        .stage = finer ? Stage::waiting : Stage::uploading,
        .bytes = finer ? mipTailBytes(extent.width, extent.height, texture->getMipLevels()) : 0
      });
    }

    return true;
  }

  bool TextureStreamer::isChanging(const Texture2D& texture) const
  {
    return std::ranges::any_of(m_changes, [&texture](const Change& change) {
      return change.texture.lock().get() == &texture;
    });
  }

  bool TextureStreamer::update()
  {
    if (m_changes.empty() && m_reading == 0)
    {
      return false;
    }

    const bool replaced = finishUploads();

    takeResults();

    upload();

    startReading();

    eraseDone();

    return replaced;
  }

  void TextureStreamer::cancel() const
  {
    for (const Change& change : m_changes)
    {
      change.cancellation.cancel();
    }
  }

  bool TextureStreamer::finishUploads()
  {
    bool replaced = false;

    for (Change& change : m_changes)
    {
      const std::shared_ptr<Texture2D> texture = change.texture.lock();

      if (!texture)
      {
        end(change);
      }
      else if (change.stage == Stage::finishing && texture->isChangeReady())
      {
        texture->finishChange();
        end(change);
        replaced = true;
      }
    }

    return replaced;
  }

  void TextureStreamer::takeResults()
  {
    m_results->drain([this](Result& result) {
      --m_reading;

      const auto change = std::ranges::find(m_changes, result.id, &Change::id);

      if (change == m_changes.end() || change->stage != Stage::reading)
      {
        freeChain(result.chain);
        return;
      }

      change->chain = std::move(result.chain);
      change->stage = Stage::uploading;

      if (change->chain.empty())
      {
        end(*change);
      }
    });
  }

  void TextureStreamer::upload()
  {
    // What makes textures smaller first: it needs nothing of the frame's bytes and gives memory back
    for (const bool finer : { false, true })
    {
      for (Change& change : m_changes)
      {
        if (change.stage != Stage::uploading || change.chain.empty() == finer)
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
  }

  bool TextureStreamer::uploadPart(Change& change,
                                   Texture2D& texture)
  {
    const bool finer = !change.chain.empty();

    // Asked first, so that the image is not made before there is anything to put in it
    if (finer && nextUploadPart(s_minUploadPart, m_uploadQueue->getPendingBytes(),
                                m_uploadQueue->getBytesPerFrame()) == 0)
    {
      return false;
    }

    if (!change.begun && !texture.beginChange(change.mipLevels))
    {
      end(change);
      return true;
    }

    change.begun = true;

    // What the queue already holds goes first. The staging buffers are made and written here, so this bounds the
    // frame's work too.
    const uint64_t bytes = nextUploadPart(texture.getChangeBytesLeft(), m_uploadQueue->getPendingBytes(),
                                          m_uploadQueue->getBytesPerFrame());

    if (!texture.uploadChange(change.chain, bytes, *m_uploadQueue))
    {
      end(change);
    }
    else if (texture.getChangeBytesLeft() == 0)
    {
      change.stage = Stage::finishing;
      freeChain(change.chain);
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
      if (change.stage != Stage::waiting)
      {
        continue;
      }

      if (!canRead(*pool, change.bytes))
      {
        return;
      }

      if (const std::shared_ptr<Texture2D> texture = change.texture.lock())
      {
        read(*pool, *texture, change);
      }
    }
  }

  bool TextureStreamer::canRead(const JobPool& pool,
                                const uint64_t bytes) const
  {
    if (m_reading >= maxReading(pool))
    {
      return false;
    }

    uint64_t decoded = 0;

    for (const Change& change : m_changes)
    {
      const bool held = change.stage == Stage::reading || !change.chain.empty();

      decoded += held ? change.bytes : 0;
    }

    return decoded == 0 || decoded + bytes <= maxDecodedBytes;
  }

  void TextureStreamer::read(JobPool& pool,
                             const Texture2D& texture,
                             Change& change)
  {
    // The pool drops a job it was told is cancelled without running it, so the job checks the token itself: every one
    // that runs reports a result, which is what makes room for the next
    pool.submit(Job([id = change.id, source = texture.getSource(), extent = texture.getExtent(),
                     maxDimension = m_maxDimension, cancellation = change.cancellation, results = m_results] {
      results->push({ .id = id, .chain = tryLoad(source, extent, maxDimension, cancellation) });
    }), jobPriority);

    change.stage = Stage::reading;
    ++m_reading;
  }

  void TextureStreamer::end(Change& change) const
  {
    change.cancellation.cancel();
    change.stage = Stage::done;
    freeChain(change.chain);
  }

  void TextureStreamer::freeChain(MipChain& chain) const
  {
    if (chain.empty())
    {
      return;
    }

    // Giving back tens of megabytes takes milliseconds, so a worker does it
    if (const std::shared_ptr<JobPool> pool = m_jobPool.lock())
    {
      pool->submit(Job([freed = std::move(chain)] {}), jobPriority);
    }
  }

  void TextureStreamer::eraseDone()
  {
    std::erase_if(m_changes, [](const Change& change) { return change.stage == Stage::done; });
  }

} // namespace vke
