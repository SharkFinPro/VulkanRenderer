#ifndef VKE_IMAGES_H
#define VKE_IMAGES_H

#include "components/logicalDevice/MemoryRecovery.h"
#include "components/logicalDevice/PooledMemory.h"
#include <vulkan/vulkan_raii.hpp>
#include <memory>

namespace vke {

  class LogicalDevice;

  namespace Images {

    struct ImageConfig {
      vk::ImageCreateFlags flags;
      vk::Extent3D extent;
      uint32_t mipLevels;
      vk::SampleCountFlagBits numSamples;
      vk::Format format;
      vk::ImageTiling tiling;
      vk::ImageUsageFlags usage;
      vk::ImageType imageType;
      uint32_t layerCount;
      vk::MemoryPropertyFlags properties;
      MemoryRecovery recovery = MemoryRecovery::reclaim;
      // Replaced by a smaller or larger image as memory allows
      bool streamed = false;
      // Another format views of the image may have, compatible with its own; eUndefined: none
      vk::Format secondViewFormat = vk::Format::eUndefined;
    };

    // An image and the memory it is bound to, declared first so that the image is destroyed first
    struct BoundImage {
      PooledMemory memory;
      vk::raii::Image image = nullptr;
    };

    [[nodiscard]] BoundImage createImage(const std::shared_ptr<LogicalDevice>& logicalDevice,
                                         const ImageConfig& imageConfig);

    void transitionImageLayout(const std::shared_ptr<LogicalDevice>& logicalDevice,
                               vk::CommandPool commandPool,
                               vk::Image image,
                               vk::Format format,
                               vk::ImageLayout oldLayout,
                               vk::ImageLayout newLayout,
                               uint32_t mipLevels,
                               uint32_t layerCount);

    void copyBufferToImage(const std::shared_ptr<LogicalDevice>& logicalDevice,
                           vk::CommandPool commandPool,
                           vk::Buffer buffer,
                           vk::Image image,
                           uint32_t width,
                           uint32_t height,
                           uint32_t depth);

    vk::raii::ImageView createImageView(const std::shared_ptr<LogicalDevice>& logicalDevice,
                                        vk::Image image,
                                        vk::Format format,
                                        vk::ImageAspectFlags aspectFlags,
                                        uint32_t mipLevels,
                                        vk::ImageViewType viewType,
                                        uint32_t layerCount,
                                        uint32_t baseArrayLayer = 0);

    bool hasStencilComponent(vk::Format format);

  } // namespace Images

} // namespace vke

#endif //VKE_IMAGES_H
