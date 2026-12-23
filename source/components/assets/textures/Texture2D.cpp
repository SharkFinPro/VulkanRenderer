#include "Texture2D.h"
#include "ImageFile.h"
#include "components/logicalDevice/LogicalDevice.h"
#include "components/physicalDevice/PhysicalDevice.h"
#include "utilities/Buffers.h"
#include "utilities/Images.h"
#include <algorithm>
#include <cmath>
#include <cstring>

namespace vke {

  Texture2D::Texture2D(const std::shared_ptr<LogicalDevice>& logicalDevice,
                       const vk::CommandPool commandPool,
                       const char* path,
                       const vk::SamplerAddressMode samplerAddressMode)
    : Texture(logicalDevice, samplerAddressMode)
  {
    createTextureImage(logicalDevice, commandPool, path);

    createImageView(logicalDevice);
  }

  vk::Extent2D Texture2D::getExtent() const
  {
    return { m_width, m_height };
  }

  vk::Image Texture2D::getImage() const
  {
    return *m_textureImage;
  }

  void Texture2D::createTextureImage(const std::shared_ptr<LogicalDevice>& logicalDevice,
                                     const vk::CommandPool commandPool,
                                     const char* path)
  {
    const uint32_t maxDimension = logicalDevice->getPhysicalDevice()->getDeviceProperties().limits.maxImageDimension2D;

    ImageFile file = loadImageFile(path, maxDimension);

    m_width = file.width;
    m_height = file.height;

    m_mipLevels = static_cast<uint32_t>(std::floor(std::log2(std::max(m_width, m_height)))) + 1;

    const vk::DeviceSize imageSize = file.byteCount();

    vk::raii::Buffer stagingBuffer = nullptr;
    vk::raii::DeviceMemory stagingBufferMemory = nullptr;
    Buffers::createBuffer(logicalDevice, imageSize, vk::BufferUsageFlagBits::eTransferSrc,
                          vk::MemoryPropertyFlagBits::eHostVisible | vk::MemoryPropertyFlagBits::eHostCoherent,
                          stagingBuffer, stagingBufferMemory);

    Buffers::doMappedMemoryOperation(stagingBufferMemory, [&file, imageSize](void* data) {
      memcpy(data, file.pixels.get(), imageSize);
    });

    file.pixels.reset();

    auto [image, imageMemory] = Images::createImage(
      logicalDevice,
      {
        {},
        vk::Extent3D{
          m_width,
          m_height,
          1,
        },
        m_mipLevels,
        vk::SampleCountFlagBits::e1,
        vk::Format::eR8G8B8A8Unorm,
        vk::ImageTiling::eOptimal,
        vk::ImageUsageFlagBits::eTransferSrc | vk::ImageUsageFlagBits::eTransferDst | vk::ImageUsageFlagBits::eSampled,
        vk::ImageType::e2D,
        1,
        vk::MemoryPropertyFlagBits::eDeviceLocal
      }
    );

    m_textureImage = std::move(image);
    m_textureImageMemory = std::move(imageMemory);

    Images::transitionImageLayout(logicalDevice, commandPool, m_textureImage, vk::Format::eR8G8B8A8Unorm,
                                  vk::ImageLayout::eUndefined, vk::ImageLayout::eTransferDstOptimal, m_mipLevels, 1);
    Images::copyBufferToImage(logicalDevice, commandPool, stagingBuffer, m_textureImage, m_width, m_height, 1);
    // Transitioned to vk::ImageLayout::eShaderReadOnlyOptimal while generating mipmaps

    generateMipmaps(logicalDevice, commandPool, *m_textureImage, vk::Format::eR8G8B8A8Unorm,
                    static_cast<int32_t>(m_width), static_cast<int32_t>(m_height), m_mipLevels);
  }

  void Texture2D::createImageView(const std::shared_ptr<LogicalDevice>& logicalDevice)
  {
    m_textureImageView = Images::createImageView(
      logicalDevice,
      m_textureImage,
      vk::Format::eR8G8B8A8Unorm,
      vk::ImageAspectFlagBits::eColor,
      m_mipLevels,
      vk::ImageViewType::e2D,
      1
    );

    m_imageInfo.imageView = *m_textureImageView;
  }

} // namespace vke