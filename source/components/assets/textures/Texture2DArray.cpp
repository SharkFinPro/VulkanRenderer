#include "Texture2DArray.h"
#include "MipChain.h"
#include "Texture2D.h"
#include "components/commandBuffer/SingleUseCommandBuffer.h"
#include "components/logicalDevice/LogicalDevice.h"
#include "components/logicalDevice/MemoryRecovery.h"
#include "components/physicalDevice/PhysicalDevice.h"
#include "components/uploadQueue/UploadRequest.h"
#include "utilities/Images.h"
#include "utilities/LightingSpace.h"
#include "utilities/UploadSchedule.h"
#include <algorithm>
#include <array>
#include <cstddef>
#include <memory>
#include <span>
#include <stdexcept>
#include <utility>
#include <vector>

namespace vke {

  namespace {

    // The array's, which its sources share: decoded when sampled in the linear lighting space
    vk::Format arrayFormat(const LogicalDevice& logicalDevice)
    {
      return logicalDevice.getLightingSpace() == LightingSpace::linear ? vk::Format::eR8G8B8A8Srgb
                                                                       : vk::Format::eR8G8B8A8Unorm;
    }

    using Layout = vk::ImageLayout;

    struct Scope {
      vk::PipelineStageFlags2 stage;
      vk::AccessFlags2 access;
    };

    constexpr Scope s_transferWrite { vk::PipelineStageFlagBits2::eTransfer, vk::AccessFlagBits2::eTransferWrite };
    constexpr Scope s_transferRead { vk::PipelineStageFlagBits2::eTransfer, vk::AccessFlagBits2::eTransferRead };
    // Every stage that may sample the array: fragment and, with ray tracing, the closest hit shader
    constexpr Scope s_sampled { vk::PipelineStageFlagBits2::eAllCommands, vk::AccessFlagBits2::eShaderSampledRead };

    void barrier(const SingleUseCommandBuffer& commandBuffer,
                 const vk::Image image,
                 const vk::ImageSubresourceRange& range,
                 const Layout oldLayout,
                 const Layout newLayout,
                 const Scope& src,
                 const Scope& dst)
    {
      const vk::ImageMemoryBarrier2 imageBarrier {
        .srcStageMask = src.stage,
        .srcAccessMask = src.access,
        .dstStageMask = dst.stage,
        .dstAccessMask = dst.access,
        .oldLayout = oldLayout,
        .newLayout = newLayout,
        .srcQueueFamilyIndex = vk::QueueFamilyIgnored,
        .dstQueueFamilyIndex = vk::QueueFamilyIgnored,
        .image = image,
        .subresourceRange = range
      };

      const vk::DependencyInfo dependencyInfo {
        .imageMemoryBarrierCount = 1,
        .pImageMemoryBarriers = &imageBarrier
      };

      commandBuffer.pipelineBarrier(dependencyInfo);
    }

    vk::ImageSubresourceRange colorRange(const uint32_t baseMip,
                                         const uint32_t mipCount,
                                         const uint32_t baseLayer,
                                         const uint32_t layerCount)
    {
      return {
        .aspectMask = vk::ImageAspectFlagBits::eColor,
        .baseMipLevel = baseMip,
        .levelCount = mipCount,
        .baseArrayLayer = baseLayer,
        .layerCount = layerCount
      };
    }

    // Records and submits commands, and waits for them
    template <typename F>
    void submitAndWait(const std::shared_ptr<LogicalDevice>& logicalDevice,
                       const vk::CommandPool commandPool,
                       F&& record)
    {
      const SingleUseCommandBuffer commandBuffer(logicalDevice, commandPool, logicalDevice->getGraphicsQueue());

      commandBuffer.record([&] { record(commandBuffer); });
    }

    // The largest width and height among the sources, 1x1 with none
    vk::Extent2D arrayExtent(const std::span<const Texture2DArrayLayer> layers)
    {
      vk::Extent2D extent { 1, 1 };

      for (const Texture2DArrayLayer& layer : layers)
      {
        if (layer.source)
        {
          const vk::Extent2D sourceExtent = layer.source->getExtent();
          extent.width = std::max(extent.width, sourceExtent.width);
          extent.height = std::max(extent.height, sourceExtent.height);
        }
      }

      return extent;
    }

    void checkBlitSupport(const std::shared_ptr<LogicalDevice>& logicalDevice)
    {
      const vk::Format format = arrayFormat(*logicalDevice);
      const auto features = logicalDevice->getPhysicalDevice()->getFormatProperties(format).optimalTilingFeatures;
      constexpr auto required = vk::FormatFeatureFlagBits::eSampledImageFilterLinear |
                                vk::FormatFeatureFlagBits::eBlitSrc | vk::FormatFeatureFlagBits::eBlitDst;

      if ((features & required) != required)
      {
        throw std::runtime_error("texture image format does not support linear blitting!");
      }
    }

    vk::ImageBlit makeBlit(const vk::ImageSubresourceLayers& src,
                           const vk::Extent2D srcExtent,
                           const vk::ImageSubresourceLayers& dst,
                           const vk::Extent2D dstExtent)
    {
      return {
        .srcSubresource = src,
        .srcOffsets = std::array {
          vk::Offset3D{ 0, 0, 0 },
          vk::Offset3D{ static_cast<int32_t>(srcExtent.width), static_cast<int32_t>(srcExtent.height), 1 }
        },
        .dstSubresource = dst,
        .dstOffsets = std::array {
          vk::Offset3D{ 0, 0, 0 },
          vk::Offset3D{ static_cast<int32_t>(dstExtent.width), static_cast<int32_t>(dstExtent.height), 1 }
        }
      };
    }

    // A layer that takes a texture, and where that texture's levels go in it
    struct LayerCopy {
      vk::Image image;
      uint32_t layer = 0;
      vk::Extent2D extent;
      vk::Extent2D sourceExtent;
      // The array's level that has the size of the source's level sourceLevel. From there on both have the same sizes, so
      // the source's levels are copied as they are. The levels before are the source's finest, scaled up.
      uint32_t level = 0;
      uint32_t sourceLevel = 0;
      uint32_t levelCount = 0;
    };

    vk::Extent2D levelExtent(const vk::Extent2D extent,
                             const uint32_t level)
    {
      return { mipExtent(extent.width, level), mipExtent(extent.height, level) };
    }

    LayerCopy makeLayerCopy(const vk::Image image,
                            const uint32_t layer,
                            const vk::Extent2D extent,
                            const vk::Extent2D sourceExtent)
    {
      const uint32_t levels = mipLevelCount(extent.width, extent.height);
      const uint32_t sourceLevels = mipLevelCount(sourceExtent.width, sourceExtent.height);

      // The source is not larger, so counted from the 1x1 level both end with, it is the finest that can match
      uint32_t level = levels - sourceLevels;

      while (levelExtent(extent, level) != levelExtent(sourceExtent, level - (levels - sourceLevels)))
      {
        ++level;
      }

      return {
        .image = image,
        .layer = layer,
        .extent = extent,
        .sourceExtent = sourceExtent,
        .level = level,
        .sourceLevel = level - (levels - sourceLevels),
        .levelCount = levels - level
      };
    }

    // Fills the levels before the first that is copied: level 0 from the source's, which is ready to be read, and each
    // of the others from the one before. The layer is and stays ready to be written.
    void scaleFinestLevels(const SingleUseCommandBuffer& commandBuffer,
                           const LayerCopy& copy,
                           const vk::Image source)
    {
      const auto layers = [&copy](const uint32_t level) {
        return vk::ImageSubresourceLayers { vk::ImageAspectFlagBits::eColor, level, copy.layer, 1 };
      };

      if (copy.level > 0)
      {
        commandBuffer.blitImage(source, Layout::eTransferSrcOptimal, copy.image, Layout::eTransferDstOptimal,
                                makeBlit({ vk::ImageAspectFlagBits::eColor, 0, 0, 1 }, copy.sourceExtent,
                                         layers(0), copy.extent),
                                vk::Filter::eLinear);
      }

      for (uint32_t level = 1; level < copy.level; ++level)
      {
        const auto previous = colorRange(level - 1, 1, copy.layer, 1);

        barrier(commandBuffer, copy.image, previous, Layout::eTransferDstOptimal, Layout::eTransferSrcOptimal,
                s_transferWrite, s_transferRead);

        commandBuffer.blitImage(copy.image, Layout::eTransferSrcOptimal, copy.image, Layout::eTransferDstOptimal,
                                makeBlit(layers(level - 1), levelExtent(copy.extent, level - 1),
                                         layers(level), levelExtent(copy.extent, level)),
                                vk::Filter::eLinear);

        barrier(commandBuffer, copy.image, previous, Layout::eTransferSrcOptimal, Layout::eTransferDstOptimal,
                s_transferRead, s_transferWrite);
      }
    }

    // For a texture that holds all of its levels uncompressed
    void copyResidentSource(const SingleUseCommandBuffer& commandBuffer,
                            const LayerCopy& copy,
                            const Texture2D& source)
    {
      const auto range = colorRange(0, source.getMipLevels(), 0, 1);

      // Earlier frames on the queue may still be sampling the source
      barrier(commandBuffer, source.getImage(), range, Layout::eShaderReadOnlyOptimal, Layout::eTransferSrcOptimal,
              { vk::PipelineStageFlagBits2::eAllCommands,
                vk::AccessFlagBits2::eShaderSampledRead | vk::AccessFlagBits2::eShaderRead },
              s_transferRead);

      scaleFinestLevels(commandBuffer, copy, source.getImage());

      std::vector<vk::ImageCopy> regions;

      for (uint32_t i = 0; i < copy.levelCount; ++i)
      {
        const vk::Extent2D extent = levelExtent(copy.extent, copy.level + i);

        regions.push_back({
          .srcSubresource = { vk::ImageAspectFlagBits::eColor, copy.sourceLevel + i, 0, 1 },
          .dstSubresource = { vk::ImageAspectFlagBits::eColor, copy.level + i, copy.layer, 1 },
          .extent = { extent.width, extent.height, 1 }
        });
      }

      commandBuffer.copyImage(source.getImage(), Layout::eTransferSrcOptimal, copy.image, Layout::eTransferDstOptimal,
                              regions);

      barrier(commandBuffer, source.getImage(), range, Layout::eTransferSrcOptimal, Layout::eShaderReadOnlyOptimal,
              s_transferRead, s_sampled);
    }

    // Whether a texture's image lacks levels, or has them in a format that cannot be copied to the array's
    bool isPartial(const std::shared_ptr<Texture2D>& source)
    {
      return source && (source->getResidentMipLevels() < source->getMipLevels() || source->isCompressed());
    }

    // All levels of a source, uncompressed. A compressed texture's are not stored: they would take several times the
    // room of what the cache keeps for it.
    MipChain loadUncompressed(const LogicalDevice& logicalDevice,
                              const Texture2D& texture,
                              JobPool* jobPool)
    {
      TextureSource source = texture.getSource();
      const bool stores = source.compression == TextureCompression::none;
      source.compression = TextureCompression::none;

      return loadMipChain(source, logicalDevice.getPhysicalDevice()->getDeviceProperties().limits.maxImageDimension2D,
                          texture.getEncoding(), { .pool = jobPool, .stores = stores });
    }

    // All levels of the layers that take a solid color or a texture the GPU has all of
    void fillLayers(const SingleUseCommandBuffer& commandBuffer,
                    const vk::Image image,
                    const vk::Extent2D extent,
                    const std::span<const Texture2DArrayLayer> layers,
                    const LightingSpace space)
    {
      const uint32_t mipLevels = mipLevelCount(extent.width, extent.height);

      for (uint32_t i = 0; i < layers.size(); ++i)
      {
        const Texture2DArrayLayer& layer = layers[i];

        if (!layer.source)
        {
          // Clearing an sRGB image takes linear values
          const glm::vec4 fill = sceneColor(layer.fill, space);
          const vk::ClearColorValue color { std::array { fill.r, fill.g, fill.b, fill.a } };

          commandBuffer.clearColorImage(image, Layout::eTransferDstOptimal, color, colorRange(0, mipLevels, i, 1));
        }
        else if (!isPartial(layer.source))
        {
          copyResidentSource(commandBuffer, makeLayerCopy(image, i, extent, layer.source->getExtent()), *layer.source);
        }
      }
    }

    // Copies a texture that does not hold all of its levels uncompressed, read from its source again, into the layers
    // that take it. Each step is waited for, so that what it needed goes before the next.
    class PartialSourceLoader {
    public:
      PartialSourceLoader(const std::shared_ptr<LogicalDevice>& logicalDevice,
                          const vk::CommandPool commandPool,
                          const Texture2D& source,
                          JobPool* jobPool)
        : m_logicalDevice(logicalDevice),
          m_commandPool(commandPool),
          m_chain(loadUncompressed(*logicalDevice, source, jobPool))
      {
      }

      void copyTo(const LayerCopy& copy) const
      {
        if (copy.level > 0)
        {
          scaleFrom(copy);
        }

        upload(copy.image, copy.layer, copy.level, copy.sourceLevel, copy.levelCount);
      }

    private:
      const std::shared_ptr<LogicalDevice>& m_logicalDevice;
      vk::CommandPool m_commandPool;
      MipChain m_chain;

      // The finest level goes through an image of its own, since only an image can be scaled
      void scaleFrom(const LayerCopy& copy) const
      {
        const Images::BoundImage finest = Images::createImage(m_logicalDevice, {
          .extent = { copy.sourceExtent.width, copy.sourceExtent.height, 1 },
          .mipLevels = 1,
          .numSamples = vk::SampleCountFlagBits::e1,
          .format = arrayFormat(*m_logicalDevice),
          .tiling = vk::ImageTiling::eOptimal,
          .usage = vk::ImageUsageFlagBits::eTransferSrc | vk::ImageUsageFlagBits::eTransferDst,
          .imageType = vk::ImageType::e2D,
          .layerCount = 1,
          .properties = vk::MemoryPropertyFlagBits::eDeviceLocal
        });

        submit([&](const SingleUseCommandBuffer& commandBuffer) {
          barrier(commandBuffer, *finest.image, colorRange(0, 1, 0, 1), Layout::eUndefined,
                  Layout::eTransferDstOptimal, { vk::PipelineStageFlagBits2::eTopOfPipe, {} }, s_transferWrite);
        });

        upload(*finest.image, 0, 0, 0, 1);

        submit([&](const SingleUseCommandBuffer& commandBuffer) {
          barrier(commandBuffer, *finest.image, colorRange(0, 1, 0, 1), Layout::eTransferDstOptimal,
                  Layout::eTransferSrcOptimal, s_transferWrite, s_transferRead);

          scaleFinestLevels(commandBuffer, copy, *finest.image);
        });
      }

      // Into an image that is ready to be written, in parts, so that the staging buffer stays small
      void upload(const vk::Image image,
                  const uint32_t layer,
                  const uint32_t level,
                  const uint32_t sourceLevel,
                  const uint32_t levelCount) const
      {
        MipUploadCursor cursor(mipExtent(m_chain.getWidth(), sourceLevel), mipExtent(m_chain.getHeight(), sourceLevel),
                               levelCount, texelBlock(m_chain.getFormat()));

        while (cursor.remainingBytes() > 0)
        {
          const UploadRequest staging = createUploadRequest(m_logicalDevice, {}, cursor.nextPartBytes(s_waitedPartBytes),
                                                            MemoryRecovery::reclaim);
          std::vector<vk::BufferImageCopy> regions;

          cursor.take(s_waitedPartBytes, [&](const MipRows& rows) {
            regions.push_back(staging.writeRows(rows, m_chain.getLevel(sourceLevel + rows.level),
                                                { vk::ImageAspectFlagBits::eColor, level + rows.level, layer, 1 }));
          });

          submit([&](const SingleUseCommandBuffer& commandBuffer) {
            commandBuffer.copyBufferToImage(*staging.stagingBuffer, image, Layout::eTransferDstOptimal, regions);
          });
        }
      }

      template <typename F>
      void submit(F&& record) const
      {
        submitAndWait(m_logicalDevice, m_commandPool, record);
      }
    };

    // One texture at a time, and each once however many layers take it: decoded, a large one is as large as the layer
    void copyPartialSources(const std::shared_ptr<LogicalDevice>& logicalDevice,
                            const vk::CommandPool commandPool,
                            const vk::Image image,
                            const vk::Extent2D extent,
                            const std::span<const Texture2DArrayLayer> layers,
                            JobPool* jobPool)
    {
      for (size_t first = 0; first < layers.size(); ++first)
      {
        const std::shared_ptr<Texture2D>& source = layers[first].source;
        const bool seen = std::ranges::find(layers.first(first), source, &Texture2DArrayLayer::source) !=
                          layers.first(first).end();

        if (!isPartial(source) || seen)
        {
          continue;
        }

        const PartialSourceLoader loader(logicalDevice, commandPool, *source, jobPool);

        for (size_t i = first; i < layers.size(); ++i)
        {
          if (layers[i].source == source)
          {
            loader.copyTo(makeLayerCopy(image, static_cast<uint32_t>(i), extent, source->getExtent()));
          }
        }
      }
    }

  } // namespace

  Texture2DArray::Texture2DArray(const std::shared_ptr<LogicalDevice>& logicalDevice,
                                 const vk::CommandPool commandPool,
                                 const std::span<const Texture2DArrayLayer> layers,
                                 const vk::SamplerAddressMode samplerAddressMode,
                                 JobPool* jobPool)
    : Texture(logicalDevice, samplerAddressMode)
  {
    if (layers.empty())
    {
      throw std::invalid_argument("A texture array needs at least one layer.");
    }

    m_layerCount = static_cast<uint32_t>(layers.size());

    createTextureImage(logicalDevice, commandPool, layers, jobPool);

    createImageView(logicalDevice);
  }

  uint32_t Texture2DArray::getLayerCount() const
  {
    return m_layerCount;
  }

  void Texture2DArray::createTextureImage(const std::shared_ptr<LogicalDevice>& logicalDevice,
                                          const vk::CommandPool commandPool,
                                          const std::span<const Texture2DArrayLayer> layers,
                                          JobPool* jobPool)
  {
    checkBlitSupport(logicalDevice);

    const vk::Extent2D extent = arrayExtent(layers);

    m_mipLevels = mipLevelCount(extent.width, extent.height);

    auto [imageMemory, image] = Images::createImage(
      logicalDevice,
      {
        {},
        vk::Extent3D{ extent.width, extent.height, 1 },
        m_mipLevels,
        vk::SampleCountFlagBits::e1,
        arrayFormat(*logicalDevice),
        vk::ImageTiling::eOptimal,
        vk::ImageUsageFlagBits::eTransferSrc | vk::ImageUsageFlagBits::eTransferDst | vk::ImageUsageFlagBits::eSampled,
        vk::ImageType::e2D,
        m_layerCount,
        vk::MemoryPropertyFlagBits::eDeviceLocal
      }
    );

    m_textureImage = std::move(image);
    m_textureImageMemory = std::move(imageMemory);

    const vk::Image dst = *m_textureImage;

    submitAndWait(logicalDevice, commandPool, [&](const SingleUseCommandBuffer& commandBuffer) {
      barrier(commandBuffer, dst, colorRange(0, m_mipLevels, 0, m_layerCount),
              Layout::eUndefined, Layout::eTransferDstOptimal,
              { vk::PipelineStageFlagBits2::eTopOfPipe, {} }, s_transferWrite);

      fillLayers(commandBuffer, dst, extent, layers, logicalDevice->getLightingSpace());
    });

    copyPartialSources(logicalDevice, commandPool, dst, extent, layers, jobPool);

    submitAndWait(logicalDevice, commandPool, [&](const SingleUseCommandBuffer& commandBuffer) {
      barrier(commandBuffer, dst, colorRange(0, m_mipLevels, 0, m_layerCount), Layout::eTransferDstOptimal,
              Layout::eShaderReadOnlyOptimal, s_transferWrite, s_sampled);
    });
  }

  void Texture2DArray::createImageView(const std::shared_ptr<LogicalDevice>& logicalDevice)
  {
    m_textureImageView = Images::createImageView(
      logicalDevice,
      m_textureImage,
      arrayFormat(*logicalDevice),
      vk::ImageAspectFlagBits::eColor,
      m_mipLevels,
      vk::ImageViewType::e2DArray,
      m_layerCount
    );

    m_imageInfo.imageView = *m_textureImageView;
  }

} // namespace vke
