#ifndef VKE_GLYPHATLASLAYOUT_H
#define VKE_GLYPHATLASLAYOUT_H

#include <cmath>
#include <cstddef>
#include <cstdint>

namespace vke {

  // A square grid of cells, each as large as the largest glyph.
  struct GlyphAtlasLayout {
    uint32_t glyphWidth = 0;
    uint32_t glyphHeight = 0;
    uint32_t glyphsPerRow = 0;
    // 64 bit: a large font size can ask for more than 32 bits hold
    uint64_t width = 0;
    uint64_t height = 0;
  };

  [[nodiscard]] inline GlyphAtlasLayout layoutGlyphAtlas(const std::size_t glyphCount,
                                                         const uint32_t maxGlyphWidth,
                                                         const uint32_t maxGlyphHeight)
  {
    const auto glyphsPerRow = static_cast<uint32_t>(std::ceil(std::sqrt(static_cast<double>(glyphCount))));

    return {
      .glyphWidth = maxGlyphWidth,
      .glyphHeight = maxGlyphHeight,
      .glyphsPerRow = glyphsPerRow,
      .width = static_cast<uint64_t>(glyphsPerRow) * maxGlyphWidth,
      .height = static_cast<uint64_t>(glyphsPerRow) * maxGlyphHeight
    };
  }

} // namespace vke

#endif //VKE_GLYPHATLASLAYOUT_H
