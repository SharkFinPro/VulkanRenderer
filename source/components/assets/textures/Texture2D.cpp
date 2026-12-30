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

    constexpr MipEncoding encodingOf(const vk::Format format)
    {
      return format == vk::Format::eR8G8B8A8Srgb ? MipEncoding::srgb : MipEncoding::linear;
    }

  } // namespace

  Texture2D::Texture2D(const std::shared_ptr<LogicalDevice>& logicalDevice,
                       const vk::CommandPool commandPool,
                       TextureSource source,
                       const vk::SamplerAddressMode samplerAddressMode,
                       const MipsNeeded& needed,
                       JobPool* jobPool)
    : Texture(logicalDevice, samplerAddressMode),
      m_source(std::move(source))
  {
    load(commandPool, needed, jobPool);
  }

  Texture2D::~Texture2D()
  {
    if (!m_logicalDevice)
    {
      return;
    }

    m_logicalDevice->addTextureBytes(-static_cast<int64_t>(m_residentBytes), -static_cast<int64_t>(m_fullBytes));

    dropChange();
  }

  void Texture2D::destroyVulkanObjects()
  {
    m_change.reset();

    m_logicalDevice->addTextureBytes(-static_cast<int64_t>(m_residentBytes), -static_cast<int64_t>(m_fullBytes));

    Texture::destroyVulkanObjects();
  }

  vk::Extent2D Texture2D::getExtent() const
  {
    return { m_source.width, m_source.height };
  }

  vk::Image Texture2D::getImage() const
  {
    return *m_textureImage;
  }

  uint32_t Texture2D::getMipLevels() const
  {
    return mipLevelCount(m_source.width, m_source.height);
  }

  uint32_t Texture2D::getFloorMipLevels() const
  {
    return mipFloorCount(m_source.width, m_source.height);
  }

  uint32_t Texture2D::getResidentMipLevels() const
  {
    return m_mipLevels;
  }

  ResidentMipsStatus Texture2D::getResidentMipsStatus() const
  {
    return m_residentMipsStatus;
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

  void Texture2D::addMaterial(const std::shared_ptr<Material>& material)
  {
    if (m_materials.size() >= m_materialPruneThreshold)
    {
      std::erase_if(m_materials, [](const std::weak_ptr<Material>& weak) { return weak.expired(); });

      m_materialPruneThreshold = std::max<size_t>(16, m_materials.size() * 2);
    }

    m_materials.push_back(material);
  }

  const std::vector<std::weak_ptr<Material>>& Texture2D::getMaterials() const
  {
    return m_materials;
  }

  void Texture2D::load(const vk::CommandPool commandPool,
                       const MipsNeeded& needed,
                       JobPool* jobPool)
  {
    const vk::PhysicalDeviceProperties properties = m_logicalDevice->getPhysicalDevice()->getDeviceProperties();

    const MipChain chain = loadMipChain(m_source, properties.limits.maxImageDimension2D, getEncoding(),
                                        { .pool = jobPool, .needed = needed });

    m_source.width = chain.getWidth();
    m_source.height = chain.getHeight();
    m_mipLevels = 0;

    createChange(neededMipLevels(m_source.width, m_source.height, needed), MemoryRecovery::reclaim);

    while (getChangeBytesLeft() > 0)
    {
      UploadRequest request = createUploadRequest(m_logicalDevice, m_change->upload,
                                                  m_change->cursor.nextPartBytes(s_waitedPartBytes),
                                                  MemoryRecovery::reclaim);

      fillRequest(request, chain, s_waitedPartBytes);

      UploadRecorder::submitAndWait(m_logicalDevice, commandPool, request);
    }

    m_fullBytes = mipTailBytes(m_source.width, m_source.height, getMipLevels());
    m_logicalDevice->addTextureBytes(0, static_cast<int64_t>(m_fullBytes));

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

    m_change.emplace(Change{});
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
      .recovery = recovery,
      .streamed = true
    });

    m_change->image.memory = std::move(memory);
    m_change->image.image = std::move(image);

    createImageView(m_logicalDevice);
  }

  uint64_t Texture2D::getChangeBytesLeft() const
  {
    return m_change->cursor.remainingBytes();
  }

  uint64_t Texture2D::getChangeImageBytes() const
  {
    return m_change ? mipTailBytes(m_source.width, m_source.height, m_change->mipLevels) : 0;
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
      upload.copies.push_back(request.writeRows(rows, chain.getLevel(finestLevel + rows.level),
                                                { vk::ImageAspectFlagBits::eColor, rows.level, 0, 1 }));
    });

    request.completes = change.cursor.remainingBytes() == 0;
    change.begun = true;
  }

  bool Texture2D::isChangeReady() const
  {
    return m_change && m_change->upload->ready;
  }

  std::weak_ptr<const void> Texture2D::finishChange()
  {
    std::weak_ptr<const void> replaced = replaceImage(std::move(m_change->image), m_change->mipLevels);

    m_change.reset();

    updateResidentBytes();

    return replaced;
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

  bool Texture2D::shrinkNow(const uint32_t mipLevels,
                            const vk::CommandPool commandPool)
  {
    if (!beginChange(mipLevels))
    {
      return false;
    }

    // All it needs is in the image it has
    UploadRequest request = createUploadRequest(m_logicalDevice, m_change->upload, 0, MemoryRecovery::none);

    fillRequest(request, {}, 0);

    UploadRecorder::submitAndWait(m_logicalDevice, commandPool, request);

    finishChange();

    return true;
  }

  vk::Extent2D Texture2D::extentFor(const uint32_t mipLevels) const
  {
    const uint32_t level = getMipLevels() - mipLevels;

    return { mipExtent(m_source.width, level), mipExtent(m_source.height, level) };
  }

  void Texture2D::updateResidentBytes()
  {
    const uint64_t bytes = mipTailBytes(m_source.width, m_source.height, m_mipLevels);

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
