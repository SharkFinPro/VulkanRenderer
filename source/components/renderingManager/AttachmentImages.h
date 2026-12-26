#ifndef VKE_ATTACHMENTIMAGES_H
#define VKE_ATTACHMENTIMAGES_H

#include <vulkan/vulkan_raii.hpp>
#include <memory>
#include <utility>

namespace vke {

  class LogicalDevice;

  // Helpers for the images a view's prepasses render into and later passes sample (VelocityTarget, GBufferTarget)

  // A single sample, single level, device local 2D image that is sampled besides its attachment usage
  [[nodiscard]] std::pair<vk::raii::Image, vk::raii::DeviceMemory> createSampledAttachmentImage(
    const std::shared_ptr<LogicalDevice>& logicalDevice,
    vk::Extent2D extent,
    vk::Format format,
    vk::ImageUsageFlags attachmentUsage);

  // The one level and layer of an image from one stage, access and layout to the next
  [[nodiscard]] vk::ImageMemoryBarrier2 attachmentBarrier(vk::Image image,
                                                          vk::ImageAspectFlags aspectMask,
                                                          std::pair<vk::PipelineStageFlags2, vk::AccessFlags2> src,
                                                          std::pair<vk::PipelineStageFlags2, vk::AccessFlags2> dst,
                                                          std::pair<vk::ImageLayout, vk::ImageLayout> layouts);

} // namespace vke

#endif //VKE_ATTACHMENTIMAGES_H
