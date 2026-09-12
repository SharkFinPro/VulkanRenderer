#ifndef VKE_SCREENSHOT_H
#define VKE_SCREENSHOT_H

#include <vulkan/vulkan_raii.hpp>
#include <memory>
#include <string>

namespace vke {

  class LogicalDevice;

  namespace Screenshot {

    // Reads a rendered image back off the device and writes it as a PNG.
    //
    // **The caller must have idled the device**: this issues its own single-use
    // command buffers and does not synchronise against in-flight frames.
    // `layout` is the image's current layout, and is restored before returning.
    bool save(const std::shared_ptr<LogicalDevice>& logicalDevice,
              vk::CommandPool commandPool,
              vk::Image image,
              vk::Extent2D extent,
              vk::ImageLayout layout,
              const std::string& path);

  } // namespace Screenshot

} // namespace vke

#endif //VKE_SCREENSHOT_H
