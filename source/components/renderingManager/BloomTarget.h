#ifndef VKE_BLOOMTARGET_H
#define VKE_BLOOMTARGET_H

#include "components/logicalDevice/PooledMemory.h"
#include "Bloom.h"
#include <vulkan/vulkan_raii.hpp>
#include <memory>
#include <vector>

namespace vke {

  class LogicalDevice;
  class RenderTargetLayouts;

  // The images of one view's bloom: one image with a mip chain (bloomMipCount levels, level 0 half the view's extent,
  // in PhysicalDevice::getBloomFormat), a view of each level and a sampled-image set for each, from a pool of its own.
  // A view has one chain, not one per frame in flight: the images are written and read only inside the offscreen
  // command buffer, where barriers order a frame's passes after the previous frame's. The images start in UNDEFINED
  // and each frame's first barrier of a level takes them from whatever layout they were left in. Nothing is written
  // after construction, so the target is created before the frame that uses it is recorded, and retired whole
  // (LogicalDevice::retire) once the view stops using it.
  class BloomTarget {
  public:
    BloomTarget(const std::shared_ptr<LogicalDevice>& logicalDevice,
                const RenderTargetLayouts& layouts,
                vk::Extent2D viewExtent);

    [[nodiscard]] uint32_t getLevelCount() const;

    [[nodiscard]] vk::Extent2D getLevelExtent(uint32_t level) const;

    [[nodiscard]] vk::Image getImage() const;

    // A view of the one level, for rendering into it
    [[nodiscard]] vk::ImageView getLevelImageView(uint32_t level) const;

    // Samples the one level in SHADER_READ_ONLY_OPTIMAL
    [[nodiscard]] vk::DescriptorSet getLevelDescriptorSet(uint32_t level) const;

  private:
    void createImage(const std::shared_ptr<LogicalDevice>& logicalDevice,
                     vk::Format format,
                     uint32_t levelCount);

    void createLevels(const std::shared_ptr<LogicalDevice>& logicalDevice,
                      const RenderTargetLayouts& layouts,
                      vk::Format format);

    vk::Extent2D m_viewExtent;

    // Declared in the order they are destroyed in reverse: the sets' pool, the views, the image, its memory
    PooledMemory m_memory;
    vk::raii::Image m_image = nullptr;
    std::vector<vk::raii::ImageView> m_levelViews;
    vk::raii::DescriptorPool m_descriptorPool = nullptr;
    std::vector<vk::DescriptorSet> m_levelDescriptorSets;
  };

} // namespace vke

#endif //VKE_BLOOMTARGET_H
