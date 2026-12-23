#include "SurfaceFormat.h"
#include <algorithm>
#include <array>
#include <stdexcept>

namespace vke {

  namespace {

    constexpr std::array<vk::Format, 3> PREFERRED_FORMATS {
      vk::Format::eR8G8B8A8Unorm,
      vk::Format::eB8G8R8A8Unorm,
      vk::Format::eA8B8G8R8UnormPack32
    };

    constexpr vk::SurfaceFormatKHR displayFormat(const vk::Format format)
    {
      return { .format = format, .colorSpace = vk::ColorSpaceKHR::eSrgbNonlinear };
    }

  } // namespace

  vk::SurfaceFormatKHR chooseSurfaceFormat(const std::span<const vk::SurfaceFormatKHR> available)
  {
    if (available.empty())
    {
      throw std::runtime_error("the surface offers no swapchain formats");
    }

    if (available.size() == 1 && available.front().format == vk::Format::eUndefined)
    {
      return displayFormat(PREFERRED_FORMATS.front());
    }

    for (const vk::Format format : PREFERRED_FORMATS)
    {
      if (std::ranges::find(available, displayFormat(format)) != available.end())
      {
        return displayFormat(format);
      }
    }

    return available.front();
  }

  bool showsDisplayColorsUnchanged(const vk::SurfaceFormatKHR& surfaceFormat)
  {
    return std::ranges::any_of(PREFERRED_FORMATS, [&surfaceFormat](const vk::Format format) {
      return surfaceFormat == displayFormat(format);
    });
  }

} // namespace vke
