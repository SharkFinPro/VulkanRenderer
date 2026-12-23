#ifndef VKE_DRAW2DRUNS_H
#define VKE_DRAW2DRUNS_H

#include <algorithm>
#include <cstdint>
#include <memory>
#include <vector>

namespace vke {

  enum class Shape2D : uint8_t { rect, triangle, ellipse, glyph };

  // Consecutive instances drawn with one call: the same kind and, for glyphs, the same font
  struct Draw2DRun {
    Shape2D kind;
    uint32_t font;
    uint32_t first;
    uint32_t count;
  };

  // Counts the next instance in call order: it joins the last run when kind and font match, else starts a run. Only
  // neighbors join, so drawing the runs in order paints in call order.
  inline void appendShape2D(std::vector<Draw2DRun>& runs,
                            const Shape2D kind,
                            const uint32_t font = 0)
  {
    if (!runs.empty() && runs.back().kind == kind && runs.back().font == font)
    {
      ++runs.back().count;
      return;
    }

    const uint32_t first = runs.empty() ? 0 : runs.back().first + runs.back().count;

    runs.push_back({ kind, font, first, 1 });
  }

  // The id a run names a font by: its index among the frame's fonts, which also keeps it alive for the frame. A font
  // is one face at one size, so both split runs.
  template<typename Font>
  [[nodiscard]] uint32_t internFont2D(std::vector<std::shared_ptr<Font>>& fonts,
                                      const std::shared_ptr<Font>& font)
  {
    const auto found = std::find(fonts.begin(), fonts.end(), font);
    const auto id = static_cast<uint32_t>(found - fonts.begin());

    if (found == fonts.end())
    {
      fonts.push_back(font);
    }

    return id;
  }

} // namespace vke

#endif //VKE_DRAW2DRUNS_H
