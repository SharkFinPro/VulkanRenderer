#ifndef VKE_TEMPORALTARGET_H
#define VKE_TEMPORALTARGET_H

#include "components/logicalDevice/PooledMemory.h"
#include "Temporal.h"
#include <vulkan/vulkan_raii.hpp>
#include <array>
#include <memory>

namespace vke {

  class CommandBuffer;
  class LogicalDevice;
  class RenderTargetLayouts;

  // The history of one view's temporal anti-aliasing: two sceneColorFormat images at the view's extent, each with a
  // sampled-image set (the offscreen image layout, linear filtering) written once at construction from a pool of its
  // own. Each frame the resolve writes one image and reads the other, then the two swap roles, and the chain goes on
  // from the one just written, so nothing is copied. A view has one pair, not one per frame in flight: the resolve
  // writes and reads them inside the offscreen command buffer, where its barriers order a frame's passes after the
  // previous frames' reads. The images start in UNDEFINED. The target is created before the frame that uses it is
  // recorded, and retired whole (LogicalDevice::retire) once the view stops using it, so a new target, as after a
  // resize, starts with an invalid history. It also holds the history's state (TemporalHistory): the jitter phase,
  // whether the image it reads holds a frame, and which image is written.
  class TemporalTarget {
  public:
    TemporalTarget(const std::shared_ptr<LogicalDevice>& logicalDevice,
                   const RenderTargetLayouts& layouts,
                   vk::Extent2D viewExtent);

    [[nodiscard]] vk::Extent2D getExtent() const;

    // Takes the state of the frame about to be collected (once per rendered frame) and moves the history on
    TemporalFrame beginFrame();

    // The state beginFrame took; what the frame's recording follows
    [[nodiscard]] const TemporalFrame& getFrame() const;

    // The next frame's history is invalid and its jitter starts over
    void restart();

    // Samples the image the frame reads, the previous frame's result
    [[nodiscard]] vk::DescriptorSet getHistoryDescriptorSet() const;

    // Samples the image the frame writes, once the resolve has ended: the chain's image after the resolve
    [[nodiscard]] vk::DescriptorSet getResultDescriptorSet() const;

    // Brings the image to write to its attachment layout, discarding its contents, and begins a pass into it; the
    // first call also gives the image the frame reads a readable layout. Outside a render pass.
    void beginRendering(const std::shared_ptr<CommandBuffer>& commandBuffer);

    // Ends the pass and leaves the written image readable by the fragment shader of the next passes and of the next
    // frame's resolve
    void endRendering(const std::shared_ptr<CommandBuffer>& commandBuffer) const;

  private:
    void createImages(const std::shared_ptr<LogicalDevice>& logicalDevice);

    void createDescriptorSets(const std::shared_ptr<LogicalDevice>& logicalDevice,
                              const RenderTargetLayouts& layouts);

    vk::Extent2D m_extent;
    TemporalHistory m_history;
    TemporalFrame m_frame;

    // Whether the image the first frame reads has been given a layout
    bool m_readImageReady = false;

    // Declared in the order they are destroyed in reverse: the sets' pool, the views, the images, their memory
    std::array<PooledMemory, 2> m_memories;
    std::array<vk::raii::Image, 2> m_images { nullptr, nullptr };
    std::array<vk::raii::ImageView, 2> m_views { nullptr, nullptr };
    vk::raii::DescriptorPool m_descriptorPool = nullptr;
    std::array<vk::DescriptorSet, 2> m_descriptorSets {};
  };

} // namespace vke

#endif //VKE_TEMPORALTARGET_H
