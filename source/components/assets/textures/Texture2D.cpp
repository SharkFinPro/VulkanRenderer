#include "Texture2D.h"
#include "components/logicalDevice/DeviceMemoryAllocator.h"
#include "components/logicalDevice/LogicalDevice.h"
#include "components/physicalDevice/PhysicalDevice.h"
#include "components/uploadQueue/UploadQueue.h"
#include "components/uploadQueue/UploadRecorder.h"
#include "components/uploadQueue/UploadRequest.h"
#include "utilities/Images.h"
#include <algorithm>
#include <memory>
#include <utility>

namespace vke {

  namespace {

    // The engine shades in the space textures are stored in, so what is sampled is not decoded
    constexpr vk::Format s_format = vk::Format::eR8G8B8A8Unorm;

    // The most a blocking load stages at once. A larger staging buffer would get device memory of its own
    // (needsDedicatedMemory), which takes longer to allocate than the texture takes to copy.
    constexpr uint64_t s_loadPartBytes = 32ull * 1024 * 1024;

    constexpr MipEncoding encodingOf(const vk::Format format)
    {
      return format == vk::Format::eR8G8B8A8Srgb ? MipEncoding::srgb : MipEncoding::linear;
    }

  } // namespace

  Texture2D::Texture2D(const std::shared_ptr<LogicalDevice>& logicalDevice,
                       const vk::CommandPool commandPool,
                       const char* path,
                       const vk::SamplerAddressMode samplerAddressMode,
                       const TextureResidency residency)
    : Texture(logicalDevice, samplerAddressMode),
      m_source{ .path = path }
  {
    load(commandPool, residency);
  }

  Texture2D::~Texture2D()
  {
    if (!m_logicalDevice)
    {
      return;
    }

    m_logicalDevice->addTextureBytes(-static_cast<int64_t>(m_residentBytes),
                                     -static_cast<int64_t>(mipTailBytes(m_width, m_height, getMipLevels())));

    if (m_change)
    {
      dropChange();

      // While the texture waited to be destroyed the queue may still have recorded a part, which read this image
      m_logicalDevice->retireHandles(ViewedImage {
        .memory = std::move(m_textureImageMemory),
        .image = std::move(m_textureImage),
        .view = std::move(m_textureImageView)
      });
    }
  }

  void Texture2D::destroyVulkanObjects()
  {
    m_change.reset();

    m_logicalDevice->addTextureBytes(-static_cast<int64_t>(m_residentBytes),
                                     -static_cast<int64_t>(mipTailBytes(m_width, m_height, getMipLevels())));

    Texture::destroyVulkanObjects();
  }

  vk::Extent2D Texture2D::getExtent() const
  {
    return { m_width, m_height };
  }

  vk::Image Texture2D::getImage() const
  {
    return *m_textureImage;
  }

  uint32_t Texture2D::getMipLevels() const
  {
    return mipLevelCount(m_width, m_height);
  }

  uint32_t Texture2D::getFloorMipLevels() const
  {
    return mipFloorCount(m_width, m_height);
  }

  uint32_t Texture2D::getResidentMipLevels() const
  {
    return m_mipLevels;
  }

  const TextureSource& Texture2D::getSource() const
  {
    return m_source;
  }

  vk::Extent2D Texture2D::getResidentExtent() const
  {
    return extentFor(m_mipLevels);
  }

  MipEncoding Texture2D::getEncoding()
  {
    return encodingOf(s_format);
  }

  void Texture2D::load(const vk::CommandPool commandPool,
                       const TextureResidency residency)
  {
    const vk::PhysicalDeviceProperties properties = m_logicalDevice->getPhysicalDevice()->getDeviceProperties();

    const MipChain chain = loadMipChain(m_source, properties.limits.maxImageDimension2D, getEncoding());

    m_width = chain.getWidth();
    m_height = chain.getHeight();
    m_mipLevels = 0;

    createChange(residency == TextureResidency::full ? getMipLevels() : getFloorMipLevels(), MemoryRecovery::reclaim);

    while (getChangeBytesLeft() > 0)
    {
      UploadRequest request = createUploadRequest(m_logicalDevice, m_change->upload,
                                                  m_change->cursor.nextPartBytes(s_loadPartBytes),
                                                  MemoryRecovery::reclaim);

      fillRequest(request, chain, s_loadPartBytes);

      UploadRecorder::submitAndWait(m_logicalDevice, commandPool, request);
    }

    m_logicalDevice->addTextureBytes(0, static_cast<int64_t>(mipTailBytes(m_width, m_height, getMipLevels())));

    finishChange();
  }

  bool Texture2D::beginChange(const uint32_t mipLevels)
  {
    try
    {
      createChange(mipLevels, MemoryRecovery::none);
    }
    catch (const vk::SystemError& error)
    {
      m_change.reset();

      if (!isOutOfMemory(error))
      {
        throw;
      }

      return false;
    }

    return true;
  }

  void Texture2D::createChange(const uint32_t mipLevels,
                               const MemoryRecovery recovery)
  {
    const vk::Extent2D extent = extentFor(mipLevels);
    const uint32_t newLevels = mipLevels - std::min(mipLevels, m_mipLevels);

    m_change.emplace();
    m_change->mipLevels = mipLevels;
    m_change->cursor = MipUploadCursor(extent.width, extent.height, newLevels, s_mipTexelBytes);
    m_change->upload = std::make_shared<UploadState>();

    auto [memory, image] = Images::createImage(m_logicalDevice, {
      .extent = { extent.width, extent.height, 1 },
      .mipLevels = mipLevels,
      .numSamples = vk::SampleCountFlagBits::e1,
      .format = s_format,
      .tiling = vk::ImageTiling::eOptimal,
      .usage = vk::ImageUsageFlagBits::eTransferSrc | vk::ImageUsageFlagBits::eTransferDst |
               vk::ImageUsageFlagBits::eSampled,
      .imageType = vk::ImageType::e2D,
      .layerCount = 1,
      .properties = vk::MemoryPropertyFlagBits::eDeviceLocal,
      .recovery = recovery
    });

    m_change->image.memory = std::move(memory);
    m_change->image.image = std::move(image);

    createImageView(m_logicalDevice);
  }

  uint64_t Texture2D::getChangeBytesLeft() const
  {
    return m_change->cursor.remainingBytes();
  }

  bool Texture2D::uploadChange(const MipChain& chain,
                               const uint64_t allowedBytes,
                               UploadQueue& uploadQueue)
  {
    try
    {
      UploadRequest request = uploadQueue.createRequest(m_change->upload, m_change->cursor.nextPartBytes(allowedBytes),
                                                        MemoryRecovery::none);

      fillRequest(request, chain, allowedBytes);

      uploadQueue.enqueue(std::move(request));
    }
    catch (const vk::SystemError& error)
    {
      if (!isOutOfMemory(error))
      {
        throw;
      }

      dropChange();

      return false;
    }

    return true;
  }

  void Texture2D::fillRequest(UploadRequest& request,
                              const MipChain& chain,
                              const uint64_t allowedBytes)
  {
    Change& change = *m_change;
    const uint32_t kept = std::min(change.mipLevels, m_mipLevels);

    UploadImage& upload = request.image.emplace();
    upload.destination = *change.image.image;
    upload.extent = extentFor(change.mipLevels);
    upload.mipLevels = change.mipLevels;
    upload.first = !change.begun;

    if (upload.first && kept > 0)
    {
      // Both images end at the same 1x1 level
      upload.kept = UploadKeptMips {
        .source = *m_textureImage,
        .sourceLevel = m_mipLevels - kept,
        .destinationLevel = change.mipLevels - kept,
        .levelCount = kept
      };
    }

    const uint32_t finestLevel = getMipLevels() - change.mipLevels;

    change.cursor.take(allowedBytes, [&](const MipRows& rows) {
      const unsigned char* texels = chain.getLevel(finestLevel + rows.level);
      const uint64_t rowBytes = rows.bytes / rows.rowCount;

      request.write(rows.offset, texels + rows.firstRow * rowBytes, rows.bytes);

      upload.copies.push_back({
        .bufferOffset = rows.offset,
        .imageSubresource = {
          .aspectMask = vk::ImageAspectFlagBits::eColor,
          .mipLevel = rows.level,
          .layerCount = 1
        },
        .imageOffset = { 0, static_cast<int32_t>(rows.firstRow), 0 },
        .imageExtent = { rows.width, rows.rowCount, 1 }
      });
    });

    request.completes = change.cursor.remainingBytes() == 0;
    change.begun = true;
  }

  bool Texture2D::isChangeReady() const
  {
    return m_change && m_change->upload->ready;
  }

  void Texture2D::finishChange()
  {
    replaceImage(std::move(m_change->image), m_change->mipLevels);

    m_change.reset();

    updateResidentBytes();
  }

  void Texture2D::dropChange()
  {
    if (!m_change)
    {
      return;
    }

    // The queue drops the requests of an owner that is gone. What it recorded already still uses the image.
    m_logicalDevice->retireHandles(std::move(m_change->image));
    m_change.reset();
  }

  vk::Extent2D Texture2D::extentFor(const uint32_t mipLevels) const
  {
    const uint32_t level = getMipLevels() - mipLevels;

    return { mipExtent(m_width, level), mipExtent(m_height, level) };
  }

  void Texture2D::updateResidentBytes()
  {
    const uint64_t bytes = mipTailBytes(m_width, m_height, m_mipLevels);

    m_logicalDevice->addTextureBytes(static_cast<int64_t>(bytes) - static_cast<int64_t>(m_residentBytes), 0);

    m_residentBytes = bytes;
  }

  void Texture2D::createImageView(const std::shared_ptr<LogicalDevice>& logicalDevice)
  {
    m_change->image.view = Images::createImageView(
      logicalDevice,
      *m_change->image.image,
      s_format,
      vk::ImageAspectFlagBits::eColor,
      m_change->mipLevels,
      vk::ImageViewType::e2D,
      1
    );
  }

} // namespace vke
