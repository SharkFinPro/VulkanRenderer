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

} // namespace vke

#endif //VKE_RENDERTARGETFORMATS_H
