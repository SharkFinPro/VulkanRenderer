#ifndef VKE_TEXELBLOCK_H
#define VKE_TEXELBLOCK_H

#include <cstdint>

namespace vke {

  // The least part of an image that is stored by itself: a texel, or a square of them in a compressed format
  struct TexelBlock {
    uint32_t bytes = 4;
    // Texels a side
    uint32_t extent = 1;

    // How many of them that many texels a side take, of which the last may be partly beyond the edge
    [[nodiscard]] constexpr uint32_t count(const uint32_t texels) const
    {
      return texels / extent + (texels % extent != 0 ? 1 : 0);
    }
  };

} // namespace vke

#endif //VKE_TEXELBLOCK_H
