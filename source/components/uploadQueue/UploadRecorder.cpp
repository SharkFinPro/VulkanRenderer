#include "UploadRecorder.h"
#include "components/commandBuffer/CommandBuffer.h"
#include "components/commandBuffer/SingleUseCommandBuffer.h"
#include "components/logicalDevice/LogicalDevice.h"
#include "components/physicalDevice/PhysicalDevice.h"
#include <algorithm>
#include <cstdint>

namespace vke {

  namespace {

    // Every stage that may read what is uploaded. All graphics stages, since a pipeline may read a mesh's buffers as
    // storage in any of them (geometry shaders do).
    vk::PipelineStageFlags2 readerStages(const bool rayTracing)
    {
      vk::PipelineStageFlags2 stages = vk::PipelineStageFlagBits2::eAllGraphics |
                                       vk::PipelineStageFlagBits2::eComputeShader;

      if (rayTracing)
      {
        stages |= vk::PipelineStageFlagBits2::eAccelerationStructureBuildKHR |
                  vk::PipelineStageFlagBits2::eRayTracingShaderKHR;
      }

      return stages;
    }

    vk::ImageMemoryBarrier2 levelBarrier(const vk::Image image,
                                         const uint32_t firstLevel,
                                         const uint32_t levelCount)
    {
      return {
        .srcQueueFamilyIndex = vk::QueueFamilyIgnored,
        .dstQueueFamilyIndex = vk::QueueFamilyIgnored,
        .image = image,
        .subresourceRange = {
          .aspectMask = vk::ImageAspectFlagBits::eColor,
          .baseMipLevel = firstLevel,
          .levelCount = levelCount,
          .baseArrayLayer = 0,
          .layerCount = 1
        }
      };
    }

    vk::ImageMemoryBarrier2 beginWriting(const UploadImage& image)
    {
      vk::ImageMemoryBarrier2 barrier = levelBarrier(image.destination, 0, image.mipLevels);
      barrier.dstStageMask = vk::PipelineStageFlagBits2::eCopy;
      barrier.dstAccessMask = vk::AccessFlagBits2::eTransferWrite;
      barrier.oldLayout = vk::ImageLayout::eUndefined;
      barrier.newLayout = vk::ImageLayout::eTransferDstOptimal;

      return barrier;
    }

    vk::ImageMemoryBarrier2 endWriting(const UploadImage& image,
                                       const vk::PipelineStageFlags2 readers)
    {
      vk::ImageMemoryBarrier2 barrier = levelBarrier(image.destination, 0, image.mipLevels);
      barrier.srcStageMask = vk::PipelineStageFlagBits2::eCopy;
      barrier.srcAccessMask = vk::AccessFlagBits2::eTransferWrite;
      barrier.dstStageMask = readers;
      barrier.dstAccessMask = vk::AccessFlagBits2::eShaderSampledRead;
      barrier.oldLayout = vk::ImageLayout::eTransferDstOptimal;
      barrier.newLayout = vk::ImageLayout::eShaderReadOnlyOptimal;

      return barrier;
    }

    // Frames before this one may still sample the source
    vk::ImageMemoryBarrier2 beginReading(const UploadKeptMips& kept,
                                         const vk::PipelineStageFlags2 readers)
    {
      vk::ImageMemoryBarrier2 barrier = levelBarrier(kept.source, kept.sourceLevel, kept.levelCount);
      barrier.srcStageMask = readers;
      barrier.dstStageMask = vk::PipelineStageFlagBits2::eCopy;
      barrier.dstAccessMask = vk::AccessFlagBits2::eTransferRead;
      barrier.oldLayout = vk::ImageLayout::eShaderReadOnlyOptimal;
      barrier.newLayout = vk::ImageLayout::eTransferSrcOptimal;

      return barrier;
    }

    // And this one still does
    vk::ImageMemoryBarrier2 endReading(const UploadKeptMips& kept,
                                       const vk::PipelineStageFlags2 readers)
    {
      vk::ImageMemoryBarrier2 barrier = levelBarrier(kept.source, kept.sourceLevel, kept.levelCount);
      barrier.srcStageMask = vk::PipelineStageFlagBits2::eCopy;
      barrier.dstStageMask = readers;
      barrier.dstAccessMask = vk::AccessFlagBits2::eShaderSampledRead;
      barrier.oldLayout = vk::ImageLayout::eTransferSrcOptimal;
      barrier.newLayout = vk::ImageLayout::eShaderReadOnlyOptimal;

      return barrier;
    }

    vk::ImageCopy keptLevelCopy(const UploadImage& image,
                                const UploadKeptMips& kept,
                                const uint32_t index)
    {
      const uint32_t level = kept.destinationLevel + index;

      return {
        .srcSubresource = {
          .aspectMask = vk::ImageAspectFlagBits::eColor,
          .mipLevel = kept.sourceLevel + index,
          .layerCount = 1
        },
        .dstSubresource = {
          .aspectMask = vk::ImageAspectFlagBits::eColor,
          .mipLevel = level,
          .layerCount = 1
        },
        .extent = {
          .width = std::max(image.extent.width >> level, 1u),
          .height = std::max(image.extent.height >> level, 1u),
          .depth = 1
        }
      };
    }

    void recordBufferCopies(const CommandBuffer& commandBuffer,
                            const UploadRequest& request)
    {
      for (const UploadCopy& copy : request.copies)
      {
        const vk::BufferCopy region {
          .srcOffset = copy.sourceOffset,
          .dstOffset = copy.destinationOffset,
          .size = copy.size
        };

        commandBuffer.copyBuffer(*request.stagingBuffer, copy.destination, region);
      }
    }

  } // namespace

  void UploadRecorder::record(const CommandBuffer& commandBuffer,
                              const std::span<const UploadRequest> requests,
                              const bool rayTracing)
  {
    const vk::PipelineStageFlags2 readers = readerStages(rayTracing);

    recordImagesBefore(commandBuffer, requests, readers);

    for (const UploadRequest& request : requests)
    {
      recordBufferCopies(commandBuffer, request);

      if (request.image)
      {
        recordImageCopies(commandBuffer, request);
      }
    }

    recordBarrierAfter(commandBuffer, requests, readers);
  }

  void UploadRecorder::submitAndWait(const std::shared_ptr<LogicalDevice>& logicalDevice,
                                     const vk::CommandPool commandPool,
                                     const UploadRequest& request)
  {
    const auto commandBuffer = SingleUseCommandBuffer(logicalDevice, commandPool, logicalDevice->getGraphicsQueue());

    commandBuffer.record([&commandBuffer, &logicalDevice, &request] {
      UploadRecorder recorder;
      recorder.record(commandBuffer, { &request, 1 }, logicalDevice->getPhysicalDevice()->supportsRayTracing());
    });
  }

  void UploadRecorder::recordImagesBefore(const CommandBuffer& commandBuffer,
                                          const std::span<const UploadRequest> requests,
                                          const vk::PipelineStageFlags2 readers)
  {
    m_imageBarriers.clear();

    for (const UploadRequest& request : requests)
    {
      if (!request.image || !request.image->first)
      {
        continue;
      }

      m_imageBarriers.push_back(beginWriting(*request.image));

      if (request.image->kept)
      {
        m_imageBarriers.push_back(beginReading(*request.image->kept, readers));
      }
    }

    if (!m_imageBarriers.empty())
    {
      commandBuffer.pipelineBarrier({
        .imageMemoryBarrierCount = static_cast<uint32_t>(m_imageBarriers.size()),
        .pImageMemoryBarriers = m_imageBarriers.data()
      });
    }
  }

  void UploadRecorder::recordImageCopies(const CommandBuffer& commandBuffer,
                                         const UploadRequest& request)
  {
    const UploadImage& image = *request.image;

    if (image.kept)
    {
      m_keptCopies.clear();

      for (uint32_t i = 0; i < image.kept->levelCount; ++i)
      {
        m_keptCopies.push_back(keptLevelCopy(image, *image.kept, i));
      }

      commandBuffer.copyImage(image.kept->source, vk::ImageLayout::eTransferSrcOptimal, image.destination,
                              vk::ImageLayout::eTransferDstOptimal, m_keptCopies);
    }

    if (!image.copies.empty())
    {
      commandBuffer.copyBufferToImage(*request.stagingBuffer, image.destination, vk::ImageLayout::eTransferDstOptimal,
                                      image.copies);
    }
  }

  void UploadRecorder::recordBarrierAfter(const CommandBuffer& commandBuffer,
                                          const std::span<const UploadRequest> requests,
                                          const vk::PipelineStageFlags2 readers)
  {
    m_imageBarriers.clear();
    bool copiedBuffers = false;

    for (const UploadRequest& request : requests)
    {
      copiedBuffers = copiedBuffers || !request.copies.empty();

      if (request.image && request.image->kept)
      {
        m_imageBarriers.push_back(endReading(*request.image->kept, readers));
      }

      if (request.image && request.completes)
      {
        m_imageBarriers.push_back(endWriting(*request.image, readers));
      }
    }

    if (!copiedBuffers && m_imageBarriers.empty())
    {
      return;
    }

    const vk::MemoryBarrier2 bufferBarrier {
      .srcStageMask = vk::PipelineStageFlagBits2::eCopy,
      .srcAccessMask = vk::AccessFlagBits2::eTransferWrite,
      .dstStageMask = readers,
      .dstAccessMask = vk::AccessFlagBits2::eVertexAttributeRead |
                       vk::AccessFlagBits2::eIndexRead |
                       vk::AccessFlagBits2::eShaderStorageRead |
                       vk::AccessFlagBits2::eShaderRead
    };

    commandBuffer.pipelineBarrier({
      .memoryBarrierCount = copiedBuffers ? 1u : 0u,
      .pMemoryBarriers = &bufferBarrier,
      .imageMemoryBarrierCount = static_cast<uint32_t>(m_imageBarriers.size()),
      .pImageMemoryBarriers = m_imageBarriers.data()
    });
  }

} // namespace vke
