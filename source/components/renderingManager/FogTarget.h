#ifndef VKE_FOGTARGET_H
#define VKE_FOGTARGET_H

#include "Fog.h"
#include <vulkan/vulkan_raii.hpp>
#include <memory>
#include <span>
#include <vector>

namespace vke {

  class LogicalDevice;
  class RenderTargetLayouts;

  // What a view's fog holds: two RGBA16F froxel volumes (fogGrid by s_fogSliceCount), one of scattering and extinction
  // written by the inject pass and one of integrated in-scatter and transmittance written by the integrate pass, and per
  // frame in flight a uniform buffer and a set (RenderTargetLayouts::getFogDescriptorSetLayout) that also binds the
  // view's prepass depth and that frame's scene image. A view has one pair of volumes, not one per frame in flight: they
  // are written and read inside one command buffer, where barriers order a frame's passes after the previous frame's.
  // The images start in UNDEFINED. The sets are written at construction, so the target is created before the frame that
  // uses it is recorded, and retired whole (LogicalDevice::retire) once the view stops using it.
  class FogTarget {
  public:
    // depthView is the prepass depth (DepthStencilReadOnlyOptimal when read) and sceneViews the scene image of each frame
    // in flight (General when written); both outlive every use of the sets
    FogTarget(const std::shared_ptr<LogicalDevice>& logicalDevice,
              const RenderTargetLayouts& layouts,
              vk::Extent2D viewExtent,
              vk::ImageView depthView,
              std::span<const vk::ImageView> sceneViews);

    [[nodiscard]] FogGrid getGrid() const;

    [[nodiscard]] vk::Image getScatteringImage() const;

    [[nodiscard]] vk::Image getIntegratedImage() const;

    [[nodiscard]] vk::DescriptorSet getDescriptorSet(uint32_t currentFrame) const;

    // Writes the frame's uniform block, which the GPU reads once the frame is submitted
    void update(uint32_t currentFrame,
                const FogUniform& uniform) const;

    // Counts the frames recorded, for the dither
    [[nodiscard]] uint32_t advanceFrame();

  private:
    struct Volume {
      vk::raii::DeviceMemory memory = nullptr;
      vk::raii::Image image = nullptr;
      vk::raii::ImageView view = nullptr;
    };

    struct Frame {
      vk::raii::DeviceMemory memory = nullptr;
      vk::raii::Buffer buffer = nullptr;
      void* mapped = nullptr;
      vk::DescriptorSet descriptorSet = nullptr;
    };

    [[nodiscard]] Volume createVolume(const std::shared_ptr<LogicalDevice>& logicalDevice,
                                      vk::ImageUsageFlags usage) const;

    void createFrames(const std::shared_ptr<LogicalDevice>& logicalDevice,
                      const RenderTargetLayouts& layouts,
                      size_t frameCount);

    void writeDescriptorSet(const LogicalDevice& logicalDevice,
                            const RenderTargetLayouts& layouts,
                            const Frame& frame,
                            vk::ImageView depthView,
                            vk::ImageView sceneView) const;

    FogGrid m_grid;
    uint32_t m_frame = 0;

    // Declared in the order they are destroyed in reverse: the sets' pool, the buffers, the volumes
    Volume m_scattering;
    Volume m_integrated;
    std::vector<Frame> m_frames;
    vk::raii::DescriptorPool m_descriptorPool = nullptr;
  };

} // namespace vke

#endif //VKE_FOGTARGET_H
