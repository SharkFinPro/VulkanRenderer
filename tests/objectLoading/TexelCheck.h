#ifndef VKE_OBJECTLOADING_TEXELCHECK_H
#define VKE_OBJECTLOADING_TEXELCHECK_H

#include <memory>

namespace vke {
  class AssetManager;
  class Texture2D;
}

// Whether each level the GPU holds of a texture is, byte for byte, what is made of its file on the CPU: compressed or
// not, as the texture is now. So each was uploaded or copied to its place whole.
[[nodiscard]] bool holdsItsTexels(const vke::AssetManager& assets,
                                  const std::shared_ptr<vke::Texture2D>& texture);

#endif //VKE_OBJECTLOADING_TEXELCHECK_H
