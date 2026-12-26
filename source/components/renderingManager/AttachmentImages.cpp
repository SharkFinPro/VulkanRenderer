#include "AttachmentImages.h"
#include "components/logicalDevice/LogicalDevice.h"
#include "utilities/Images.h"

namespace vke {

  std::pair<vk::raii::Image, vk::raii::DeviceMemory> createSampledAttachmentImage(
    const std::shared_ptr<LogicalDevice>& logicalDevice,
    const vk::Extent2D extent,
    const vk::Format format,
    const vk::ImageUsageFlags attachmentUsage)
  {
    return Images::createImage(
      logicalDevice,
      {
        .extent = { .width = extent.width, .height = extent.height, .depth = 1 },
        .mipLevels = 1,
        .numSamples = vk::SampleCountFlagBits::e1,
        .format = format,
        .tiling = vk::ImageTiling::eOptimal,
        .usage = attachmentUsage | vk::ImageUsageFlagBits::eSampled,
        .imageType = vk::ImageType::e2D,
        .layerCount = 1,
        .properties = vk::MemoryPropertyFlagBits::eDeviceLocal
      });
  }

  vk::ImageMemoryBarrier2 attachmentBarrier(const vk::Image image,
                                            const vk::ImageAspectFlags aspectMask,
                                            const std::pair<vk::PipelineStageFlags2, vk::AccessFlags2> src,
                                            const std::pair<vk::PipelineStageFlags2, vk::AccessFlags2> dst,
                                            const std::pair<vk::ImageLayout, vk::ImageLayout> layouts)
  {
    return {
      .srcStageMask = src.first,
      .srcAccessMask = src.second,
      .dstStageMask = dst.first,
      .dstAccessMask = dst.second,
      .oldLayout = layouts.first,
      .newLayout = layouts.second,
      .srcQueueFamilyIndex = vk::QueueFamilyIgnored,
      .dstQueueFamilyIndex = vk::QueueFamilyIgnored,
      .image = image,
      .subresourceRange = {
        .aspectMask = aspectMask,
        .baseMipLevel = 0,
        .levelCount = 1,
        .baseArrayLayer = 0,
        .layerCount = 1
      }
    };
  }

} // namespace vke
