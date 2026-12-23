#include "Texture3D.h"
#include "Texture3DSize.h"
#include "components/logicalDevice/LogicalDevice.h"
#include "components/physicalDevice/PhysicalDevice.h"
#include "utilities/Buffers.h"
#include "utilities/Images.h"
#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <memory>
#include <stdexcept>
#include <string>
#include <system_error>

namespace vke {

  namespace {

    void requireVolumeWithinLimit(const char* filename,
                                  const int width,
                                  const int height,
                                  const int depth,
                                  const uint32_t maxDimension)
    {
      const auto tooLarge = [maxDimension](const int extent) {
        return static_cast<uint32_t>(extent) > maxDimension;
      };

      if (tooLarge(width) || tooLarge(height) || tooLarge(depth))
      {
        const std::string limit = std::to_string(maxDimension);

        throw std::runtime_error("3D texture " + std::string(filename) + " is " + std::to_string(width) + " x " +
                                 std::to_string(height) + " x " + std::to_string(depth) +
                                 ", larger than the device's limit of " + limit + " x " + limit + " x " + limit);
      }
    }

  } // namespace

  std::unique_ptr<unsigned char[]> ReadTexture3D(const char* filename,
                                                 const uint32_t maxDimension,
                                                 int* width,
                                                 int* height,
                                                 int* depth)
  {
    errno = 0;
    const std::unique_ptr<FILE, int(*)(FILE*)> fp(fopen(filename, "rb"), &fclose);
    if (!fp)
    {
      const std::string reason = std::generic_category().message(errno);
      throw std::runtime_error("Cannot open the file " + std::string(filename) + " (" + reason + ")");
    }

    int nums, numt, nump;
    if (fread(&nums, 4, 1, fp.get()) != 1 ||
        fread(&numt, 4, 1, fp.get()) != 1 ||
        fread(&nump, 4, 1, fp.get()) != 1)
    {
      throw std::runtime_error("Truncated 3D texture header in " + std::string(filename));
    }

    const auto byteCount = texture3DByteCount(nums, numt, nump);
    if (!byteCount)
    {
      throw std::runtime_error("Invalid 3D texture dimensions in " + std::string(filename));
    }

    requireVolumeWithinLimit(filename, nums, numt, nump, maxDimension);

    // A header can claim far more than the file holds; refuse before allocating
    constexpr std::uintmax_t headerBytes = 12;
    std::error_code sizeError;
    const auto fileBytes = std::filesystem::file_size(filename, sizeError);
    if (sizeError || fileBytes < headerBytes || *byteCount > fileBytes - headerBytes)
    {
      throw std::runtime_error("Truncated 3D texture data in " + std::string(filename));
    }

    auto texture = std::make_unique<unsigned char[]>(*byteCount);
    if (fread(texture.get(), *byteCount, 1, fp.get()) != 1)
    {
      throw std::runtime_error("Truncated 3D texture data in " + std::string(filename));
    }

    *width  = nums;
    *height = numt;
    *depth  = nump;

    return texture;
  }

  Texture3D::Texture3D(const std::shared_ptr<LogicalDevice>& logicalDevice,
                       const vk::raii::CommandPool& commandPool,
                       const char* path,
                       const vk::SamplerAddressMode samplerAddressMode)
    : Texture(logicalDevice, samplerAddressMode)
  {
    createTextureImage(logicalDevice, commandPool, path);

    createImageView(logicalDevice);
  }

  void Texture3D::createTextureImage(const std::shared_ptr<LogicalDevice>& logicalDevice,
                                     const vk::raii::CommandPool& commandPool,
                                     const char* path)
  {
    m_mipLevels = 1;

    int width, height, depth;
    const uint32_t maxDimension = logicalDevice->getPhysicalDevice()->getDeviceProperties().limits.maxImageDimension3D;
    auto imageData = ReadTexture3D(path, maxDimension, &width, &height, &depth);

    const vk::DeviceSize imageSize = *texture3DByteCount(width, height, depth);

    vk::raii::Buffer stagingBuffer = nullptr;
    vk::raii::DeviceMemory stagingBufferMemory = nullptr;
    Buffers::createBuffer(logicalDevice, imageSize, vk::BufferUsageFlagBits::eTransferSrc,
                          vk::MemoryPropertyFlagBits::eHostVisible | vk::MemoryPropertyFlagBits::eHostCoherent,
                          stagingBuffer, stagingBufferMemory);

    Buffers::doMappedMemoryOperation(stagingBufferMemory, [&imageData, imageSize](void* data) {
      memcpy(data, imageData.get(), imageSize);
    });

    imageData.reset();

    auto [image, imageMemory] = Images::createImage(
      logicalDevice,
      {
        {},
        vk::Extent3D{
          static_cast<uint32_t>(width),
          static_cast<uint32_t>(height),
          static_cast<uint32_t>(depth),
        },
        m_mipLevels,
        vk::SampleCountFlagBits::e1,
        vk::Format::eR8G8B8A8Unorm,
        vk::ImageTiling::eOptimal,
        vk::ImageUsageFlagBits::eTransferSrc | vk::ImageUsageFlagBits::eTransferDst | vk::ImageUsageFlagBits::eSampled,
        vk::ImageType::e3D,
        1,
        vk::MemoryPropertyFlagBits::eDeviceLocal
      }
    );

    m_textureImage = std::move(image);
    m_textureImageMemory = std::move(imageMemory);

    Images::transitionImageLayout(logicalDevice, commandPool, m_textureImage, vk::Format::eR8G8B8A8Unorm,
      vk::ImageLayout::eUndefined, vk::ImageLayout::eTransferDstOptimal, m_mipLevels, 1);

    Images::copyBufferToImage(logicalDevice, commandPool, stagingBuffer, m_textureImage, width, height, depth);

    Images::transitionImageLayout(logicalDevice, commandPool, m_textureImage, vk::Format::eR8G8B8A8Unorm,
      vk::ImageLayout::eTransferDstOptimal, vk::ImageLayout::eShaderReadOnlyOptimal, m_mipLevels, 1);
  }

  void Texture3D::createImageView(const std::shared_ptr<LogicalDevice>& logicalDevice)
  {
    m_textureImageView = Images::createImageView(
      logicalDevice,
      m_textureImage,
      vk::Format::eR8G8B8A8Unorm,
      vk::ImageAspectFlagBits::eColor,
      m_mipLevels,
      vk::ImageViewType::e3D,
      1
    );

    m_imageInfo.imageView = *m_textureImageView;
  }

} // namespace vke