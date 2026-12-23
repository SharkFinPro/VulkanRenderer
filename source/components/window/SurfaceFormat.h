#ifndef VKE_SURFACEFORMAT_H
#define VKE_SURFACEFORMAT_H

#include <vulkan/vulkan.hpp>
#include <span>

namespace vke {

  // The swapchain format to use among those the surface lists. The engine writes finished display colors, so it wants
  // an 8-bit UNORM format with the sRGB nonlinear color space, in this order wherever listed:
  //   R8G8B8A8_UNORM, B8G8R8A8_UNORM, A8B8G8R8_UNORM_PACK32
  // Without one the first entry is taken. A lone UNDEFINED entry means the surface accepts any format.
  // Throws std::runtime_error when the list is empty.
  [[nodiscard]] vk::SurfaceFormatKHR chooseSurfaceFormat(std::span<const vk::SurfaceFormatKHR> available);

  // Whether an image of this format presents the values written to it unchanged, as one of the formats above does.
  [[nodiscard]] bool showsDisplayColorsUnchanged(const vk::SurfaceFormatKHR& surfaceFormat);

} // namespace vke

#endif //VKE_SURFACEFORMAT_H
