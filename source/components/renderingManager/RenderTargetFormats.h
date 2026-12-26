#ifndef VKE_RENDERTARGETFORMATS_H
#define VKE_RENDERTARGETFORMATS_H

#include <vulkan/vulkan.hpp>

namespace vke {

  // The scene pass color and its resolve, the traced color and every HDR image of the post chain
  inline constexpr vk::Format sceneColorFormat = vk::Format::eR16G16B16A16Sfloat;

  // The image the post chain ends in, which ImGui and the swapchain blit sample
  inline constexpr vk::Format displayColorFormat = vk::Format::eR8G8B8A8Unorm;

  // The velocity image of a view's prepass: UV motion in two half floats (shaders/common/Velocity.glsl)
  inline constexpr vk::Format velocityFormat = vk::Format::eR16G16Sfloat;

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

} // namespace vke

#endif //VKE_RENDERTARGETFORMATS_H
