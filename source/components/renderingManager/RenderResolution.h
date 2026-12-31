#ifndef VKE_RENDERRESOLUTION_H
#define VKE_RENDERRESOLUTION_H

#include <vulkan/vulkan_raii.hpp>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>

namespace vke {

  inline constexpr float s_minRenderScale = 0.25f;
  inline constexpr uint32_t s_minTargetHeight = 64;
  inline constexpr uint32_t s_maxTargetHeight = 16384;

  // How large a view's image is rendered, never larger than it is shown; it is stretched to the shown size.
  struct RenderResolution {
    // Of each side of the shown size, within [0.25, 1]. Ignored when targetHeight is set.
    float scale = 1.0f;
    // 0, or the image's height (64 to 16384); its width then follows the shown aspect ratio.
    uint32_t targetHeight = 0;

    [[nodiscard]] bool operator==(const RenderResolution&) const = default;
  };

  [[nodiscard]] inline bool isValidRenderResolution(const RenderResolution& resolution)
  {
    const bool scale = resolution.scale >= s_minRenderScale && resolution.scale <= 1.0f;
    const bool height = resolution.targetHeight == 0
      || (resolution.targetHeight >= s_minTargetHeight && resolution.targetHeight <= s_maxTargetHeight);

    return scale && height;
  }

  // Framebuffer pixels of a length in UI units, rounded down; 0 below none and saturated past what fits
  [[nodiscard]] inline uint32_t framebufferPixels(const float units,
                                                  const float scale)
  {
    const double pixels = static_cast<double>(units) * static_cast<double>(scale);

    if (!(pixels > 0.0))
    {
      return 0;
    }

    return static_cast<uint32_t>(std::min(pixels, static_cast<double>(std::numeric_limits<uint32_t>::max())));
  }

  // The extent, scaled down to fit images of at most maxDimension a side, keeping its aspect ratio
  [[nodiscard]] inline vk::Extent2D limitExtent(const vk::Extent2D extent,
                                                const uint32_t maxDimension)
  {
    const uint32_t longest = std::max(extent.width, extent.height);

    if (longest <= maxDimension)
    {
      return extent;
    }

    const double scale = static_cast<double>(maxDimension) / static_cast<double>(longest);

    const auto side = [scale, maxDimension](const uint32_t length) {
      return std::clamp(static_cast<uint32_t>(std::llround(static_cast<double>(length) * scale)), 1u, maxDimension);
    };

    return { side(extent.width), side(extent.height) };
  }

  // The size a view shown at the given framebuffer size is rendered at: at least 1 x 1, at most the shown size and
  // maxDimension a side, and 0 x 0 for a view without area.
  [[nodiscard]] inline vk::Extent2D resolutionExtent(const vk::Extent2D shown,
                                                     const RenderResolution& resolution)
  {
    if (shown.width == 0 || shown.height == 0)
    {
      return {};
    }

    const auto side = [](const uint32_t length, const double scale) {
      const auto scaled = static_cast<uint32_t>(std::llround(static_cast<double>(length) * scale));

      return std::clamp(scaled, 1u, length);
    };

    if (resolution.targetHeight == 0)
    {
      const auto scale = static_cast<double>(resolution.scale);

      return { side(shown.width, scale), side(shown.height, scale) };
    }

    if (resolution.targetHeight >= shown.height)
    {
      return shown;
    }

    const double scale = static_cast<double>(resolution.targetHeight) / static_cast<double>(shown.height);

    return { side(shown.width, scale), resolution.targetHeight };
  }

  [[nodiscard]] inline vk::Extent2D renderExtent(const vk::Extent2D shown,
                                                 const RenderResolution& resolution,
                                                 const uint32_t maxDimension = std::numeric_limits<uint32_t>::max())
  {
    return limitExtent(resolutionExtent(shown, resolution), maxDimension);
  }

  // Whether images of the held size, made for a view shown at the given size, are not what the resolution now asks
  // for. False for a view that was never shown or holds none.
  [[nodiscard]] inline bool renderImagesStale(const vk::Extent2D shown,
                                              const vk::Extent2D held,
                                              const RenderResolution& resolution,
                                              const uint32_t maxDimension = std::numeric_limits<uint32_t>::max())
  {
    const vk::Extent2D wanted = renderExtent(shown, resolution, maxDimension);

    return wanted.width != 0 && held.width != 0 && (wanted.width != held.width || wanted.height != held.height);
  }

} // namespace vke

#endif //VKE_RENDERRESOLUTION_H
