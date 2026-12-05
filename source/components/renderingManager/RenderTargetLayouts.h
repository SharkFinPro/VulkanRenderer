#ifndef VKE_RENDERTARGETLAYOUTS_H
#define VKE_RENDERTARGETLAYOUTS_H

#include <vulkan/vulkan_raii.hpp>
#include <memory>

namespace vke {

  class LogicalDevice;

  // The descriptor set layouts and samplers every view's RenderTarget allocates its sets with. RenderingManager owns one,
  // so pipelines can be built from the layouts before any view exists.
  class RenderTargetLayouts {
  public:
    explicit RenderTargetLayouts(const std::shared_ptr<LogicalDevice>& logicalDevice);

    // The scene image a view shows: one combined image sampler at binding 0, for the fragment stage.
    [[nodiscard]] vk::DescriptorSetLayout getOffscreenImageDescriptorSetLayout() const;

    [[nodiscard]] vk::DescriptorSetLayout getOutlineMaskDescriptorSetLayout() const;

    // The traced color (binding 0) and depth (binding 1), sampled by the composite pass.
    [[nodiscard]] vk::DescriptorSetLayout getRayTracingImagesDescriptorSetLayout() const;

    // The same two images as storage images for the ray generation shader: color at binding 0, depth at binding 1. Set 2
    // of the ray tracing pipeline.
    [[nodiscard]] vk::DescriptorSetLayout getRayTracingOutputDescriptorSetLayout() const;

    // Linear filtering, clamped to the edge
    [[nodiscard]] vk::Sampler getSampler() const;

    // Nearest filtering, for the mask and the traced images, which hold ids and depths no filter can blend
    [[nodiscard]] vk::Sampler getMaskSampler() const;

  private:
    vk::raii::Sampler m_sampler = nullptr;

    vk::raii::Sampler m_maskSampler = nullptr;

    vk::raii::DescriptorSetLayout m_offscreenImageLayout = nullptr;

    vk::raii::DescriptorSetLayout m_outlineMaskLayout = nullptr;

    vk::raii::DescriptorSetLayout m_rayTracingImagesLayout = nullptr;

    vk::raii::DescriptorSetLayout m_rayTracingOutputLayout = nullptr;
  };

} // namespace vke

#endif //VKE_RENDERTARGETLAYOUTS_H
