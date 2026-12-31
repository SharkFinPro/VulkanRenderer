#include "TextureCubemap.h"
#include "ImageFile.h"
#include "components/commandBuffer/SingleUseCommandBuffer.h"
#include "components/logicalDevice/LogicalDevice.h"
#include "components/physicalDevice/PhysicalDevice.h"
#include "utilities/Buffers.h"
#include "utilities/Images.h"
#include "utilities/LightingSpace.h"
#include <cstring>

namespace vke {

  namespace {

    // Colors, decoded when sampled in the linear lighting space
    vk::Format cubemapFormat(const LogicalDevice& logicalDevice)
    {
      return logicalDevice.getLightingSpace() == LightingSpace::linear ? vk::Format::eR8G8B8A8Srgb
                                                                       : vk::Format::eR8G8B8A8Unorm;
    }

  } // namespace

  TextureCubemap::TextureCubemap(const std::shared_ptr<LogicalDevice>& logicalDevice,
                                 const vk::raii::CommandPool& commandPool,
                                 const std::array<std::string, 6>& paths)
    : Texture(logicalDevice, vk::SamplerAddressMode::eClampToEdge)
  {
    createTextureImage(logicalDevice, commandPool, paths);

    createImageView(logicalDevice);
  }

  void TextureCubemap::createTextureImage(const std::shared_ptr<LogicalDevice>& logicalDevice,
                                          const vk::raii::CommandPool& commandPool,
                                          const std::array<std::string, 6>& paths)
  {
    const uint32_t maxDimension = logicalDevice->getPhysicalDevice()->getDeviceProperties().limits.maxImageDimensionCube;

    std::array<ImageFile, 6> faces;

    for (size_t i = 0; i < faces.size(); ++i)
    {
      faces[i] = loadImageFile(paths[i], maxDimension);

      requireCubeFace(paths[i], faces[i].width, faces[i].height, faces[0].width);
    }

    const vk::DeviceSize imageSize = faces[0].byteCount();
    const vk::DeviceSize totalSize = imageSize * faces.size();

    PooledMemory stagingBufferMemory;
    vk::raii::Buffer stagingBuffer = nullptr;
    Buffers::createBuffer(logicalDevice, totalSize, vk::BufferUsageFlagBits::eTransferSrc,
                          vk::MemoryPropertyFlagBits::eHostVisible | vk::MemoryPropertyFlagBits::eHostCoherent,
                          stagingBuffer, stagingBufferMemory);

    Buffers::doMappedMemoryOperation(stagingBufferMemory, [&faces, imageSize](void* data) {
      for (size_t i = 0; i < faces.size(); ++i)
      {
        const vk::DeviceSize offset = i * imageSize;
        memcpy(static_cast<uint8_t*>(data) + offset, faces[i].pixels.get(), imageSize);
        faces[i].pixels.reset();
      }
    });

    createImage(logicalDevice, stagingBuffer, commandPool, imageSize, faces[0].width, faces[0].height);
  }

  void TextureCubemap::createImage(const std::shared_ptr<LogicalDevice>& logicalDevice,
                                   const vk::raii::Buffer& stagingBuffer,
                                   const vk::raii::CommandPool& commandPool,
                                   const vk::DeviceSize imageSize,
                                   const uint32_t texWidth,
                                   const uint32_t texHeight)
  {
    auto [imageMemory, image] = Images::createImage(
      logicalDevice,
      {
        vk::ImageCreateFlagBits::eCubeCompatible,
        vk::Extent3D{
          texWidth,
          texHeight,
          1
        },
        1,
        vk::SampleCountFlagBits::e1,
        cubemapFormat(*logicalDevice),
        vk::ImageTiling::eOptimal,
        vk::ImageUsageFlagBits::eTransferSrc | vk::ImageUsageFlagBits::eTransferDst | vk::ImageUsageFlagBits::eSampled,
        vk::ImageType::e2D,
        6,
        vk::MemoryPropertyFlagBits::eDeviceLocal
      }
    );

    m_textureImage = std::move(image);
    m_textureImageMemory = std::move(imageMemory);

    const vk::Format format = cubemapFormat(*logicalDevice);

    Images::transitionImageLayout(logicalDevice, commandPool, m_textureImage, format,
                                  vk::ImageLayout::eUndefined, vk::ImageLayout::eTransferDstOptimal,
                                  1, 6);

    copyBufferToImage(logicalDevice, commandPool, stagingBuffer, imageSize, texWidth, texHeight);

    Images::transitionImageLayout(logicalDevice, commandPool, m_textureImage, format,
                                  vk::ImageLayout::eTransferDstOptimal,
                                  vk::ImageLayout::eShaderReadOnlyOptimal, 1, 6);
  }

  void TextureCubemap::copyBufferToImage(const std::shared_ptr<LogicalDevice>& logicalDevice,
                                         const vk::raii::CommandPool& commandPool,
                                         const vk::raii::Buffer& stagingBuffer,
                                         const vk::DeviceSize imageSize,
                                         const uint32_t textureWidth,
                                         const uint32_t textureHeight) const
  {
    std::vector<vk::BufferImageCopy> bufferCopyRegions(6);
    for (uint32_t i = 0; i < 6; ++i)
    {
      bufferCopyRegions[i].bufferOffset = i * imageSize;
      bufferCopyRegions[i].bufferRowLength = 0;
      bufferCopyRegions[i].bufferImageHeight = 0;
      bufferCopyRegions[i].imageSubresource.aspectMask = vk::ImageAspectFlagBits::eColor;
      bufferCopyRegions[i].imageSubresource.mipLevel = 0;
      bufferCopyRegions[i].imageSubresource.baseArrayLayer = i;
      bufferCopyRegions[i].imageSubresource.layerCount = 1;
      bufferCopyRegions[i].imageOffset = vk::Offset3D{ 0, 0, 0 };
      bufferCopyRegions[i].imageExtent = vk::Extent3D{ textureWidth, textureHeight, 1 };
    }

    const auto commandBuffer = SingleUseCommandBuffer(logicalDevice, commandPool, logicalDevice->getGraphicsQueue());

    commandBuffer.record([this, &commandBuffer, &stagingBuffer, bufferCopyRegions] {
      commandBuffer.copyBufferToImage(
        stagingBuffer,
        m_textureImage,
        vk::ImageLayout::eTransferDstOptimal,
        bufferCopyRegions
      );
    });
  }

  void TextureCubemap::createImageView(const std::shared_ptr<LogicalDevice>& logicalDevice)
  {
    m_textureImageView = Images::createImageView(
      logicalDevice,
      m_textureImage,
      cubemapFormat(*logicalDevice),
      vk::ImageAspectFlagBits::eColor,
      1,
      vk::ImageViewType::eCube,
      6
    );

    m_imageInfo.imageView = *m_textureImageView;
  }

} // namespace vke