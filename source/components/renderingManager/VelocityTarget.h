#ifndef VKE_VELOCITYTARGET_H
#define VKE_VELOCITYTARGET_H

#include "Velocity.h"
#include <vulkan/vulkan_raii.hpp>
#include <memory>

namespace vke {

  class CommandBuffer;
  class LogicalDevice;
  class RenderTargetLayouts;

  // The images of one view's velocity prepass: a single sample velocity image (velocityFormat) and a single sample
  // depth image (PhysicalDevice::findDepthFormat), both at the view's extent and both sampled by later passes (fragment
  // or compute), with one sampled-image set of the two (RenderTargetLayouts::getVelocityImagesDescriptorSetLayout) from
  // a pool of its own. A view has one of each, not one per frame in flight: the pass clears and writes them and the
  // passes that read them run later in the same offscreen command buffer, where the barriers order a frame's passes
  // after the previous frame's reads. The images start in UNDEFINED and each frame's first barrier takes them from
  // whatever layout they were left in. The set is written once at construction, so the target is created before the
  // frame that uses it is recorded, and retired whole (LogicalDevice::retire) once the view stops using it. It also
  // holds the view's motion history, so a new target, as after a resize, starts without motion.
  class VelocityTarget {
  public:
    VelocityTarget(const std::shared_ptr<LogicalDevice>& logicalDevice,
                   const RenderTargetLayouts& layouts,
                   vk::Extent2D viewExtent);

    [[nodiscard]] vk::Extent2D getExtent() const;

    // Velocity at binding 0 and depth at binding 1, in the layouts endRendering leaves them in
    [[nodiscard]] vk::DescriptorSet getDescriptorSet() const;

    // The depth aspect alone, in DepthStencilReadOnlyOptimal after endRendering
    [[nodiscard]] vk::ImageView getDepthImageView() const;

    [[nodiscard]] MotionHistory& getMotionHistory();

    // Brings both images to their attachment layouts, discarding their contents, and begins a pass that clears velocity
    // to (0, 0) and depth to 1. Outside a render pass.
    void beginRendering(const std::shared_ptr<CommandBuffer>& commandBuffer) const;

    // Ends the pass beginRendering began but keeps both images attachments, for a further pass that loads them (the
    // G-buffer pass), whose writes may follow this pass's
    void suspendRendering(const std::shared_ptr<CommandBuffer>& commandBuffer) const;

    // Ends the pass (beginRendering's, or the one that loaded its images) and leaves both images readable by the
    // fragment and compute shaders
    void endRendering(const std::shared_ptr<CommandBuffer>& commandBuffer) const;

    // The two images as a pass's attachments; loadOp clear clears velocity to (0, 0) and depth to 1
    [[nodiscard]] vk::RenderingAttachmentInfo velocityAttachment(vk::AttachmentLoadOp loadOp) const;

    [[nodiscard]] vk::RenderingAttachmentInfo depthAttachment(vk::AttachmentLoadOp loadOp) const;

  private:
    void createImages(const std::shared_ptr<LogicalDevice>& logicalDevice);

    void createDescriptorSet(const std::shared_ptr<LogicalDevice>& logicalDevice,
                             const RenderTargetLayouts& layouts);

    vk::Extent2D m_extent;
    vk::ImageAspectFlags m_depthAspectMask;
    MotionHistory m_motionHistory;

    // Declared in the order they are destroyed in reverse: the set's pool, the views, the images, their memory
    vk::raii::DeviceMemory m_velocityMemory = nullptr;
    vk::raii::Image m_velocityImage = nullptr;
    vk::raii::DeviceMemory m_depthMemory = nullptr;
    vk::raii::Image m_depthImage = nullptr;
    vk::raii::ImageView m_velocityView = nullptr;
    vk::raii::ImageView m_depthView = nullptr;
    vk::raii::DescriptorPool m_descriptorPool = nullptr;
    vk::DescriptorSet m_descriptorSet = nullptr;
  };

} // namespace vke

#endif //VKE_VELOCITYTARGET_H
