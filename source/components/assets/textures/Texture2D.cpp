#include "Texture2D.h"
#include "MipVulkanFormat.h"
#include "components/commandBuffer/SingleUseCommandBuffer.h"
#include "components/logicalDevice/DeviceMemoryAllocator.h"
#include "components/logicalDevice/LogicalDevice.h"
#include "components/physicalDevice/PhysicalDevice.h"
#include "components/uploadQueue/UploadQueue.h"
#include "components/uploadQueue/UploadRecorder.h"
#include "components/uploadQueue/UploadRequest.h"
#include "utilities/Buffers.h"
#include "utilities/Images.h"
#include "utilities/LightingSpace.h"
#include <algorithm>
#include <cstddef>
#include <cstring>
#include <memory>
#include <utility>
#include <vector>

namespace vke {

  namespace {

    // Makes the levels of an image that shaders sample ready to be copied, or ready for them again
    void moveForCopy(const SingleUseCommandBuffer& commandBuffer,
                     const vk::Image image,
                     const uint32_t mipLevels,
                     const bool begins)
    {
      constexpr auto sampled = vk::ImageLayout::eShaderReadOnlyOptimal;
      constexpr auto copied = vk::ImageLayout::eTransferSrcOptimal;

      const vk::ImageMemoryBarrier2 barrier {
        .srcStageMask = vk::PipelineStageFlagBits2::eAllCommands,
        .srcAccessMask = vk::AccessFlagBits2::eMemoryWrite,
        .dstStageMask = vk::PipelineStageFlagBits2::eAllCommands,
        .dstAccessMask = begins ? vk::AccessFlagBits2::eTransferRead : vk::AccessFlagBits2::eShaderSampledRead,
        .oldLayout = begins ? sampled : copied,
        .newLayout = begins ? copied : sampled,
        .srcQueueFamilyIndex = vk::QueueFamilyIgnored,
        .dstQueueFamilyIndex = vk::QueueFamilyIgnored,
        .image = image,
        .subresourceRange = { vk::ImageAspectFlagBits::eColor, 0, mipLevels, 0, 1 }
      };

      const vk::DependencyInfo dependencyInfo {
        .imageMemoryBarrierCount = 1,
        .pImageMemoryBarriers = &barrier
      };

      commandBuffer.pipelineBarrier(dependencyInfo);
    }

  } // namespace

  namespace {

    MipEncoding encodingFor(const TextureContent content,
                            const LightingSpace space)
    {
      if (content == TextureContent::data)
      {
        return MipEncoding::data;
      }

      return space == LightingSpace::linear ? MipEncoding::srgb : MipEncoding::linear;
    }

  } // namespace

  Texture2D::Texture2D(const std::shared_ptr<LogicalDevice>& logicalDevice,
                       const vk::CommandPool commandPool,
                       TextureSource source,
                       const vk::SamplerAddressMode samplerAddressMode,
                       const MipsNeeded& needed,
                       JobPool* jobPool,
                       const TextureContent content)
    : Texture(logicalDevice, samplerAddressMode),
      m_source(std::move(source)),
      m_content(content),
      m_encoding(encodingFor(content, logicalDevice->getLightingSpace()))
  {
    // Blocks keep colors that look alike, not numbers
    if (content == TextureContent::data)
    {
      m_source.compression = TextureCompression::none;
    }

    load(commandPool, needed, jobPool);
  }

  Texture2D::~Texture2D()
  {
    if (!m_logicalDevice)
    {
      return;
    }

    countBytes({});

    dropChange();
  }

  void Texture2D::destroyVulkanObjects()
  {
    m_change.reset();

    countBytes({});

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

  TextureContent Texture2D::getContent() const
  {
    return m_content;
  }

  MipEncoding Texture2D::getEncoding() const
  {
    return m_encoding;
  }

  MipFormat Texture2D::getFormat() const
  {
    return m_format;
  }

  bool Texture2D::isCompressed() const
  {
    return m_format != MipFormat::rgba8;
  }

  bool Texture2D::awaitsCompression() const
  {
    return m_format != m_source.format;
  }

  uint64_t Texture2D::getResidentBytes() const
  {
    return texelBytes(m_mipLevels, m_format);
  }

  MipChain Texture2D::readBack(const vk::CommandPool commandPool) const
  {
    const auto bytes = static_cast<size_t>(getResidentBytes());
    std::vector<vk::BufferImageCopy> regions;
    vk::DeviceSize offset = 0;

    // As StoredMips has them
    for (uint32_t level = m_mipLevels; level-- > 0;)
    {
      const vk::Extent2D extent = extentFor(m_mipLevels - level);

      regions.push_back({
        .bufferOffset = offset,
        .imageSubresource = { vk::ImageAspectFlagBits::eColor, level, 0, 1 },
        .imageExtent = { extent.width, extent.height, 1 }
      });

      offset += mipLevelBytes(extent.width, extent.height, 0, m_format);
    }

    PooledMemory memory;
    vk::raii::Buffer buffer = nullptr;
    Buffers::createBuffer(m_logicalDevice, bytes, vk::BufferUsageFlagBits::eTransferDst,
                          vk::MemoryPropertyFlagBits::eHostVisible | vk::MemoryPropertyFlagBits::eHostCoherent,
                          buffer, memory);

    const SingleUseCommandBuffer commandBuffer(m_logicalDevice, commandPool, m_logicalDevice->getGraphicsQueue());

    commandBuffer.record([&] {
      moveForCopy(commandBuffer, *m_textureImage, m_mipLevels, true);
      commandBuffer.copyImageToBuffer(*m_textureImage, vk::ImageLayout::eTransferSrcOptimal, *buffer, regions);
      moveForCopy(commandBuffer, *m_textureImage, m_mipLevels, false);
    });

    StoredMips stored {
      .width = m_source.width,
      .height = m_source.height,
      .finestLevel = getMipLevels() - m_mipLevels,
      .levelCount = m_mipLevels,
      .format = m_format,
      .texels = std::make_unique<unsigned char[]>(bytes)
    };

    Buffers::doMappedMemoryOperation(memory, [&](const void* data) { std::memcpy(stored.texels.get(), data, bytes); });

    return MipChain(std::move(stored));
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
                                        { .pool = jobPool, .needed = needed, .interim = true });

    m_source.width = chain.getWidth();
    m_source.height = chain.getHeight();
    m_source.format = finalMipFormat(m_source, chain);
    m_format = chain.getFormat();
    m_mipLevels = 0;

    MipsNeeded allowed = needed;

    if (awaitsCompression())
    {
      allowed.maxBytes = std::min(needed.maxBytes, needed.maxInterimBytes);
    }

    createChange(neededMipLevels(m_source.width, m_source.height, allowed, m_format), m_format,
                 MemoryRecovery::reclaim);

    while (getChangeBytesLeft() > 0)
    {
      UploadRequest request = createUploadRequest(m_logicalDevice, m_change->upload,
                                                  m_change->cursor.nextPartBytes(s_waitedPartBytes),
                                                  MemoryRecovery::reclaim);

      fillRequest(request, chain, s_waitedPartBytes);

      UploadRecorder::submitAndWait(m_logicalDevice, commandPool, request);
    }

    finishChange();
  }

  bool Texture2D::beginChange(const uint32_t mipLevels,
                              const MipFormat format)
  {
    try
    {
      createChange(mipLevels, format, MemoryRecovery::none);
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
                               const MipFormat format,
                               const MemoryRecovery recovery)
  {
    const vk::Extent2D extent = extentFor(mipLevels);
    const uint32_t newLevels = mipLevels - keptLevels(mipLevels, format);

    m_change.emplace(Change{});
    m_change->mipLevels = mipLevels;
    m_change->format = format;
    m_change->cursor = MipUploadCursor(extent.width, extent.height, newLevels, texelBlock(format));
    m_change->upload = std::make_shared<UploadState>();

    // ImGui draws in display values, so it takes an sRGB image through a UNORM view
    const vk::Format imGuiFormat = m_encoding == MipEncoding::srgb ? vulkanFormat(format, MipEncoding::linear)
                                                                   : vk::Format::eUndefined;

    auto [memory, image] = Images::createImage(m_logicalDevice, {
      .extent = { extent.width, extent.height, 1 },
      .mipLevels = mipLevels,
      .numSamples = vk::SampleCountFlagBits::e1,
      .format = vulkanFormat(format, m_encoding),
      .tiling = vk::ImageTiling::eOptimal,
      .usage = vk::ImageUsageFlagBits::eTransferSrc | vk::ImageUsageFlagBits::eTransferDst |
               vk::ImageUsageFlagBits::eSampled,
      .imageType = vk::ImageType::e2D,
      .layerCount = 1,
      .properties = vk::MemoryPropertyFlagBits::eDeviceLocal,
      .recovery = recovery,
      .streamed = true,
      .secondViewFormat = imGuiFormat
    });

    m_change->image.memory = std::move(memory);
    m_change->image.image = std::move(image);
    m_change->image.imGuiViewFormat = imGuiFormat;

    createImageView(m_logicalDevice);
  }

  uint64_t Texture2D::getChangeBytesLeft() const
  {
    return m_change->cursor.remainingBytes();
  }

  uint64_t Texture2D::getChangeImageBytes() const
  {
    return m_change ? texelBytes(m_change->mipLevels, m_change->format) : 0;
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
    const uint32_t kept = keptLevels(change.mipLevels, change.format);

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

    m_format = m_change->format;

    m_change.reset();

    const uint64_t bytes = getResidentBytes();

    countBytes({ .resident = bytes, .compressed = isCompressed() ? bytes : 0,
                 .full = texelBytes(getMipLevels(), m_format) });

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
    if (!beginChange(mipLevels, m_format))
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

  uint32_t Texture2D::keptLevels(const uint32_t mipLevels,
                                 const MipFormat format) const
  {
    return format == m_format ? std::min(mipLevels, m_mipLevels) : 0;
  }

  uint64_t Texture2D::texelBytes(const uint32_t mipLevels,
                                 const MipFormat format) const
  {
    return mipTailBytes(m_source.width, m_source.height, mipLevels, format);
  }

  void Texture2D::countBytes(const TexelBytes& bytes)
  {
    const auto added = [](const uint64_t now, const uint64_t before) {
      return static_cast<int64_t>(now) - static_cast<int64_t>(before);
    };

    m_logicalDevice->addTextureBytes(added(bytes.resident, m_countedBytes.resident),
                                     added(bytes.compressed, m_countedBytes.compressed),
                                     added(bytes.full, m_countedBytes.full));

    m_countedBytes = bytes;
  }

  void Texture2D::createImageView(const std::shared_ptr<LogicalDevice>& logicalDevice)
  {
    m_change->image.view = Images::createImageView(
      logicalDevice,
      *m_change->image.image,
      vulkanFormat(m_change->format, m_encoding),
      vk::ImageAspectFlagBits::eColor,
      m_change->mipLevels,
      vk::ImageViewType::e2D,
      1
    );
  }

} // namespace vke
