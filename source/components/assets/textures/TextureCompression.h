#ifndef VKE_TEXTURECOMPRESSION_H
#define VKE_TEXTURECOMPRESSION_H

#include <cstdint>

namespace vke {

  // How the GPU holds the textures that AssetManager::loadTexture loads, see EngineConfig::Assets::textureCompression
  enum class TextureCompression : uint8_t {
    // As they are: 4 bytes a texel
    none,
    // In blocks made on the job pool in the background: half a byte a texel, or one with alpha
    fast
  };

  // What is done of what was asked for, on a device that can sample compressed textures or cannot
  [[nodiscard]] constexpr TextureCompression usableCompression(const TextureCompression wanted,
                                                               const bool supported)
  {
    return supported ? wanted : TextureCompression::none;
  }

} // namespace vke

#endif //VKE_TEXTURECOMPRESSION_H
