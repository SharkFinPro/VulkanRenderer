#ifndef VKE_TEXTURE2D_H
#define VKE_TEXTURE2D_H

#include "Texture.h"
#include <cstdint>

namespace vke {

  struct GeneratedTexture;

  class Texture2D final : public Texture {
  public:
    explicit Texture2D(const std::shared_ptr<LogicalDevice>& logicalDevice,
                       vk::CommandPool commandPool,
                       const char* path,
                       vk::SamplerAddressMode samplerAddressMode);

    // Takes the same RGBA8 layout stb_image decodes to, so both constructors
    // share one upload path.
    explicit Texture2D(const std::shared_ptr<LogicalDevice>& logicalDevice,
                       vk::CommandPool commandPool,
                       const GeneratedTexture& generated,
                       vk::SamplerAddressMode samplerAddressMode);

  private:
    void loadTextureImage(const std::shared_ptr<LogicalDevice>& logicalDevice,
                          vk::CommandPool commandPool,
                          const char* path);

    void createTextureImage(const std::shared_ptr<LogicalDevice>& logicalDevice,
                            vk::CommandPool commandPool,
                            const uint8_t* pixels,
                            int32_t width,
                            int32_t height);

    void createImageView(const std::shared_ptr<LogicalDevice>& logicalDevice) override;
  };

} // namespace vke

#endif //VKE_TEXTURE2D_H
