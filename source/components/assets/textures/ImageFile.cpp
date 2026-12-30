#include "ImageFile.h"
#define STB_IMAGE_IMPLEMENTATION
#include <stb_image.h>
#include <array>
#include <cstddef>
#include <cstring>
#include <fstream>
#include <stdexcept>

namespace vke {

  namespace {

    std::runtime_error loadFailure(const std::string& path)
    {
      const char* reason = stbi_failure_reason();

      return std::runtime_error("Failed to load image " + path + ": " + (reason ? reason : "unknown reason"));
    }

    std::string sizeText(const uint32_t width,
                         const uint32_t height)
    {
      return std::to_string(width) + " x " + std::to_string(height);
    }

    // stbi_info gives a BMP stored top-down a negative height
    uint32_t magnitude(const int extent)
    {
      return extent < 0 ? 0u - static_cast<uint32_t>(extent) : static_cast<uint32_t>(extent);
    }

    void requireSupportedSize(const std::string& path,
                              const uint32_t width,
                              const uint32_t height,
                              const uint32_t maxDimension)
    {
      if (width > maxDimension || height > maxDimension)
      {
        throw std::runtime_error("Image " + path + " is " + sizeText(width, height) +
                                 ", larger than the device's limit of " + sizeText(maxDimension, maxDimension));
      }

      if (width == 0 || height == 0)
      {
        throw std::runtime_error("Image " + path + " is " + sizeText(width, height) + ", which has no pixels");
      }
    }

    // stb_image refuses a PNG of many pixels without giving its size, so that is read from the file's header
    void requireSupportedPngSize(const std::string& path,
                                 const uint32_t maxDimension)
    {
      constexpr std::array<unsigned char, 16> start {
        0x89, 'P', 'N', 'G', '\r', '\n', 0x1a, '\n', 0, 0, 0, 13, 'I', 'H', 'D', 'R'
      };
      std::array<unsigned char, start.size() + 8> header {};

      std::ifstream file(path, std::ios::binary);

      if (!file.read(reinterpret_cast<char*>(header.data()), static_cast<std::streamsize>(header.size())) ||
          std::memcmp(header.data(), start.data(), start.size()) != 0)
      {
        return;
      }

      const auto bigEndian = [&header](const std::size_t at) {
        return static_cast<uint32_t>(header[at]) << 24 | static_cast<uint32_t>(header[at + 1]) << 16 |
               static_cast<uint32_t>(header[at + 2]) << 8 | static_cast<uint32_t>(header[at + 3]);
      };

      requireSupportedSize(path, bigEndian(start.size()), bigEndian(start.size() + 4), maxDimension);
    }

  } // namespace

  void ImagePixelsDeleter::operator()(unsigned char* pixels) const
  {
    stbi_image_free(pixels);
  }

  uint64_t ImageFile::byteCount() const
  {
    return static_cast<uint64_t>(width) * height * 4;
  }

  ImageFile loadImageFile(const std::string& path,
                          const uint32_t maxDimension)
  {
    int width = 0;
    int height = 0;
    int channels = 0;

    if (stbi_info(path.c_str(), &width, &height, &channels))
    {
      requireSupportedSize(path, magnitude(width), magnitude(height), maxDimension);
    }
    else
    {
      // Not thrown here: stbi_info calls every failure an unknown image type, and decoding gives the real reason
      requireSupportedPngSize(path, maxDimension);
    }

    ImageFile image;
    image.pixels.reset(stbi_load(path.c_str(), &width, &height, &channels, STBI_rgb_alpha));

    if (!image.pixels)
    {
      throw loadFailure(path);
    }

    image.width = static_cast<uint32_t>(width);
    image.height = static_cast<uint32_t>(height);
    image.hasAlpha = channels == STBI_grey_alpha || channels == STBI_rgb_alpha;

    requireSupportedSize(path, image.width, image.height, maxDimension);

    return image;
  }

  void requireCubeFace(const std::string& path,
                       const uint32_t width,
                       const uint32_t height,
                       const uint32_t faceSize)
  {
    if (width != height)
    {
      throw std::runtime_error("Cube map face " + path + " is " + sizeText(width, height) + ", not square");
    }

    if (width != faceSize)
    {
      throw std::runtime_error("Cube map face " + path + " is " + sizeText(width, height) +
                               ", but the first face is " + sizeText(faceSize, faceSize));
    }
  }

} // namespace vke
