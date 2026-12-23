#include "ImageFile.h"
#define STB_IMAGE_IMPLEMENTATION
#include <stb_image.h>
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

    if (!stbi_info(path.c_str(), &width, &height, &channels))
    {
      throw loadFailure(path);
    }

    if (static_cast<uint32_t>(width) > maxDimension || static_cast<uint32_t>(height) > maxDimension)
    {
      throw std::runtime_error("Image " + path + " is " +
                               sizeText(static_cast<uint32_t>(width), static_cast<uint32_t>(height)) +
                               ", larger than the device's limit of " + sizeText(maxDimension, maxDimension));
    }

    ImageFile image;
    image.pixels.reset(stbi_load(path.c_str(), &width, &height, &channels, STBI_rgb_alpha));

    if (!image.pixels)
    {
      throw loadFailure(path);
    }

    image.width = static_cast<uint32_t>(width);
    image.height = static_cast<uint32_t>(height);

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
