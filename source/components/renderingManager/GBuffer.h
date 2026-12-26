#ifndef VKE_GBUFFER_H
#define VKE_GBUFFER_H

#include <vulkan/vulkan.hpp>
#include <cstdint>

namespace vke {

  // The G-buffer of a view: the surface data a full screen lighting pass reads, one sample a pixel at the view's
  // extent, 20 bytes a pixel with the velocity and depth images it shares with the view's VelocityTarget.

  // The color as the forward shaders light with it (the values the 8 bit textures hold, with no conversion). Alpha is
  // the marker: 1 where the pixel's lighting is deferred, 0 elsewhere.
  inline constexpr vk::Format gbufferColorFormat = vk::Format::eR8G8B8A8Unorm;

  // The specular color; alpha is not used
  inline constexpr vk::Format gbufferSpecularFormat = vk::Format::eR8G8B8A8Unorm;

  // The world space unit normal, octahedral (shaders/common/GBufferNormal.glsl). Vulkan requires every device to
  // render into and sample this format, which it does not for the 16 bit normalized ones.
  inline constexpr vk::Format gbufferNormalFormat = vk::Format::eR16G16Sfloat;

  // The push block of post/GBufferDebug.frag
  struct GBufferDebugPush {
    uint32_t channel = 0; // PostDebugView minus PostDebugView::gbufferColor
    float depthScale = 0.0f; // The projection's [2][2] and [3][2], which turn a depth value into a view depth
    float depthOffset = 0.0f;
    float farPlane = 1000.0f;
  };

} // namespace vke

#endif //VKE_GBUFFER_H
