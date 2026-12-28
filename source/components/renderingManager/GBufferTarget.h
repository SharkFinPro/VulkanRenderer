#ifndef VKE_GBUFFERTARGET_H
#define VKE_GBUFFERTARGET_H

#include "components/logicalDevice/PooledMemory.h"
#include <vulkan/vulkan_raii.hpp>
#include <array>
#include <memory>

namespace vke {

  class CommandBuffer;
  class LogicalDevice;
  class RenderTargetLayouts;
  class VelocityTarget;

  // The images of one view's G-buffer (GBuffer.h) other than the velocity and depth it shares with the view's
  // VelocityTarget: color, specular and normal, with one sampled-image set of those three and that depth
  // (RenderTargetLayouts::getGBufferDescriptorSetLayout). Like the velocity images there is one of each, not one per
  // frame in flight, and it is made before the frame that records it and retired whole (LogicalDevice::retire) once the
  // view stops using it. The set holds the VelocityTarget's depth view, so it must not outlive that target in use.
  class GBufferTarget {
  public:
    GBufferTarget(const std::shared_ptr<LogicalDevice>& logicalDevice,
                  const RenderTargetLayouts& layouts,
                  const VelocityTarget& velocityTarget);

    // Color, specular, normal and depth at bindings 0 to 3, in the layouts endRendering leaves them in
    [[nodiscard]] vk::DescriptorSet getDescriptorSet() const;

    // Begins the G-buffer pass, the first of the view's frame that draws into these images: its attachments are the
    // velocity image, the color, specular and normal images, in that order, and the depth, all cleared (the depth to 1,
    // the others to 0). Outside a render pass.
    void beginRendering(const std::shared_ptr<CommandBuffer>& commandBuffer,
                        const VelocityTarget& velocityTarget) const;

    // Ends the pass and leaves color, specular, normal and depth readable by the fragment and compute shaders. The
    // velocity stays an attachment, for the velocity pass (VelocityTarget::resumeRendering).
    void endRendering(const std::shared_ptr<CommandBuffer>& commandBuffer,
                      const VelocityTarget& velocityTarget) const;

  private:
    struct Attachment {
      PooledMemory memory;
      vk::raii::Image image = nullptr;
      vk::raii::ImageView view = nullptr;
    };

    vk::Extent2D m_extent;

    // Color, specular, normal. Declared before the pool, so the set's pool is destroyed first.
    std::array<Attachment, 3> m_attachments;

    vk::raii::DescriptorPool m_descriptorPool = nullptr;
    vk::DescriptorSet m_descriptorSet = nullptr;

    void createImages(const std::shared_ptr<LogicalDevice>& logicalDevice);

    void createDescriptorSet(const std::shared_ptr<LogicalDevice>& logicalDevice,
                             const RenderTargetLayouts& layouts,
                             vk::ImageView depthView);
  };

} // namespace vke

#endif //VKE_GBUFFERTARGET_H
