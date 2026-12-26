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

    // The same image as ImGui draws it: one sampled image at binding 0, for the fragment stage, defined as the ImGui
    // Vulkan backend defines its texture sets (it binds its own sampler in set 1), so ImGui::Image can draw a view from
    // a set the view owns rather than one from ImGui's fixed pool.
    [[nodiscard]] vk::DescriptorSetLayout getImGuiImageDescriptorSetLayout() const;

    [[nodiscard]] vk::DescriptorSetLayout getOutlineMaskDescriptorSetLayout() const;

    // The traced color (binding 0) and depth (binding 1), sampled by the composite pass.
    [[nodiscard]] vk::DescriptorSetLayout getRayTracingImagesDescriptorSetLayout() const;

    // The same two images as storage images for the ray generation shader: color at binding 0, depth at binding 1. Set 2
    // of the ray tracing pipeline. Null on a device without ray tracing.
    [[nodiscard]] vk::DescriptorSetLayout getRayTracingOutputDescriptorSetLayout() const;

    // Automatic exposure: the scene image sampled by compute (binding 0), the luminance histogram (binding 1) and the
    // exposure the average pass writes and the tonemap pass reads (binding 2, compute and fragment). Set 0 of the
    // exposure pipelines and set 1 of the tonemap pipeline.
    [[nodiscard]] vk::DescriptorSetLayout getExposureDescriptorSetLayout() const;

    // A view's velocity (binding 0) and depth (binding 1) images, sampled by the fragment and compute stages: set 0 of
    // the velocity debug pass, and what a later consumer of the velocity buffer (a TAA resolve) binds.
    [[nodiscard]] vk::DescriptorSetLayout getVelocityImagesDescriptorSetLayout() const;

    // A view's G-buffer: color, specular and normal (bindings 0 to 2) and the depth it shares with the velocity images
    // (binding 3), sampled by the fragment and compute stages (GBufferTarget)
    [[nodiscard]] vk::DescriptorSetLayout getGBufferDescriptorSetLayout() const;

    // The fog's passes (FogTarget): the uniform block (binding 0), the scattering and integrated volumes as storage
    // images for compute (1 and 2), and the integrated volume and the prepass depth sampled by the apply pass (3 and 4)
    [[nodiscard]] vk::DescriptorSetLayout getFogDescriptorSetLayout() const;

    // Linear filtering, clamped to the edge
    [[nodiscard]] vk::Sampler getSampler() const;

    // Nearest filtering, for the mask and the traced images, which hold ids and depths no filter can blend
    [[nodiscard]] vk::Sampler getMaskSampler() const;

  private:
    vk::raii::Sampler m_sampler = nullptr;

    vk::raii::Sampler m_maskSampler = nullptr;

    vk::raii::DescriptorSetLayout m_offscreenImageLayout = nullptr;

    vk::raii::DescriptorSetLayout m_imGuiImageLayout = nullptr;

    vk::raii::DescriptorSetLayout m_outlineMaskLayout = nullptr;

    vk::raii::DescriptorSetLayout m_rayTracingImagesLayout = nullptr;

    vk::raii::DescriptorSetLayout m_rayTracingOutputLayout = nullptr;

    vk::raii::DescriptorSetLayout m_exposureLayout = nullptr;

    vk::raii::DescriptorSetLayout m_velocityImagesLayout = nullptr;

    vk::raii::DescriptorSetLayout m_fogLayout = nullptr;

    vk::raii::DescriptorSetLayout m_gbufferLayout = nullptr;
  };

} // namespace vke

#endif //VKE_RENDERTARGETLAYOUTS_H
