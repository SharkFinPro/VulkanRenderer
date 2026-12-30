#ifndef VKE_IMAGEFILE_H
#define VKE_IMAGEFILE_H

#include <cstdint>
#include <memory>
#include <string>

namespace vke {

  struct ImagePixelsDeleter {
    void operator()(unsigned char* pixels) const;
  };

  // An image file decoded to RGBA8.
  struct ImageFile {
    std::unique_ptr<unsigned char, ImagePixelsDeleter> pixels;
    uint32_t width = 0;
    uint32_t height = 0;
    // False when the file stores no alpha, so that every texel's is 255
    bool hasAlpha = true;

    [[nodiscard]] uint64_t byteCount() const;
  };

  // Throws std::runtime_error naming the path: with the reason if the file cannot be read or decoded, or with both
  // sizes if it is wider or higher than maxDimension, which its header usually tells before it is decoded.
  [[nodiscard]] ImageFile loadImageFile(const std::string& path,
                                        uint32_t maxDimension);

  // Throws std::runtime_error naming the path unless the cube map face is square and faceSize wide.
  void requireCubeFace(const std::string& path,
                       uint32_t width,
                       uint32_t height,
                       uint32_t faceSize);

} // namespace vke

#endif //VKE_IMAGEFILE_H
