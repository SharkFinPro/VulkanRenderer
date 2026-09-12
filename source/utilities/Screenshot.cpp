#include "Screenshot.h"
#include "Buffers.h"
#include "Images.h"
#include "../components/commandBuffer/SingleUseCommandBuffer.h"
#include "../components/logicalDevice/LogicalDevice.h"

#ifndef STB_IMAGE_WRITE_IMPLEMENTATION
#define STB_IMAGE_WRITE_IMPLEMENTATION
#endif
#include <stb_image_write.h>

#include <filesystem>
#include <iostream>

namespace vke::Screenshot {

  bool save(const std::shared_ptr<LogicalDevice>& logicalDevice,
            const vk::CommandPool commandPool,
            const vk::Image image,
            const vk::Extent2D extent,
            const vk::ImageLayout layout,
            const std::string& path)
  {
    if (extent.width == 0 || extent.height == 0)
    {
      std::cerr << "Screenshot: nothing rendered yet (extent is zero)" << std::endl;
      return false;
    }

    // Offscreen colour targets are all R8G8B8A8Unorm, which is already the byte
    // order stbi_write_png expects, so no swizzle is needed. The shaders encode
    // to sRGB before writing, so the stored bytes are display-ready.
    constexpr auto format = vk::Format::eR8G8B8A8Unorm;

    const vk::DeviceSize size = static_cast<vk::DeviceSize>(extent.width) * extent.height * 4;

    vk::raii::Buffer staging = nullptr;
    vk::raii::DeviceMemory stagingMemory = nullptr;

    Buffers::createBuffer(
      logicalDevice,
      size,
      vk::BufferUsageFlagBits::eTransferDst,
      vk::MemoryPropertyFlagBits::eHostVisible | vk::MemoryPropertyFlagBits::eHostCoherent,
      staging,
      stagingMemory
    );

    Images::transitionImageLayout(logicalDevice, commandPool, image, format,
                                  layout, vk::ImageLayout::eTransferSrcOptimal, 1, 1);

    {
      const auto commandBuffer = SingleUseCommandBuffer(logicalDevice, commandPool,
                                                        logicalDevice->getGraphicsQueue());

      commandBuffer.record([&commandBuffer, image, extent, &staging] {
        Images::copyImageToBuffer(image, { 0, 0, 0 },
                                  { extent.width, extent.height, 1 },
                                  commandBuffer, *staging);
      });
    }

    // Put it back the way it was found, or the next frame's barriers will be
    // issued against a layout the image is no longer in.
    Images::transitionImageLayout(logicalDevice, commandPool, image, format,
                                  vk::ImageLayout::eTransferSrcOptimal, layout, 1, 1);

    if (const auto parent = std::filesystem::path(path).parent_path(); !parent.empty())
    {
      std::filesystem::create_directories(parent);
    }

    bool written = false;

    Buffers::doMappedMemoryOperation(stagingMemory, [&](void* data) {
      written = stbi_write_png(path.c_str(),
                               static_cast<int>(extent.width),
                               static_cast<int>(extent.height),
                               4,
                               data,
                               static_cast<int>(extent.width) * 4) != 0;
    });

    if (!written)
    {
      std::cerr << "Screenshot: failed to write " << path << std::endl;
    }

    return written;
  }

} // namespace vke::Screenshot
