#ifndef VKE_RENDERTARGET_H
#define VKE_RENDERTARGET_H

#include "ImageResource.h"
#include "components/pipelines/descriptorSets/DescriptorSet.h"
#include <vulkan/vulkan_raii.hpp>
#include <array>
#include <memory>
#include <vector>

namespace vke {

  class CommandBuffer;
  class LogicalDevice;
  class RenderTargetLayouts;

  // The images one view renders into and the descriptor sets that bind them, per frame in flight. It owns no images until
  // recreateImageResources gives it an extent. The images are created in UNDEFINED, without a queue submission; each
  // begin function brings the images it uses to their layout. Once it has images it is not resized while frames in
  // flight may use it: the view builds a new target and retires this one whole (as when the view is destroyed), so
  // every member must be destroyable on the device's own schedule, without anything else outliving it.
  class RenderTarget {
  public:
    RenderTarget(std::shared_ptr<LogicalDevice> logicalDevice,
                 vk::CommandPool commandPool,
                 std::shared_ptr<const RenderTargetLayouts> layouts);

    [[nodiscard]] ImageResource& getOffscreenResolveImageResource(uint32_t currentFrame);

    [[nodiscard]] ImageResource& getOffscreenRayTracingImageResource(uint32_t currentFrame);

    [[nodiscard]] ImageResource& getOffscreenRayTracingDepthImageResource(uint32_t currentFrame);

    [[nodiscard]] ImageResource& getMousePickingColorImageResource(uint32_t currentFrame);

    [[nodiscard]] vk::DescriptorSet getOffscreenImageDescriptorSet(uint32_t currentFrame) const;

    // The resolved image for ImGui::Image (RenderTargetLayouts::getImGuiImageDescriptorSetLayout)
    [[nodiscard]] vk::DescriptorSet getImGuiImageDescriptorSet(uint32_t currentFrame) const;

    [[nodiscard]] vk::DescriptorSet getOutlineMaskDescriptorSet(uint32_t currentFrame) const;

    // The traced color (binding 0) and depth (binding 1), for the composite pass.
    [[nodiscard]] vk::DescriptorSet getRayTracingImagesDescriptorSet(uint32_t currentFrame) const;

    // The same images as storage images, for the ray generation shader (set 2 of the ray tracing pipeline).
    [[nodiscard]] vk::DescriptorSet getRayTracingOutputDescriptorSet(uint32_t currentFrame) const;

    [[nodiscard]] vk::Extent2D getExtent() const;

    // Rebuilds the images and rewrites the sets of every frame in flight, so no command buffer may be using them: the
    // target has never been sized, or the device is idle.
    void recreateImageResources(vk::Extent2D extent);

    void beginOffscreenRendering(const std::shared_ptr<CommandBuffer>& commandBuffer,
                                 uint32_t currentFrame) const;

    void endOffscreenRendering(const std::shared_ptr<CommandBuffer>& commandBuffer,
                               uint32_t currentFrame) const;

    void beginMousePickingRendering(const std::shared_ptr<CommandBuffer>& commandBuffer,
                                    uint32_t currentFrame) const;

    void beginOutlineMaskRendering(const std::shared_ptr<CommandBuffer>& commandBuffer,
                                   uint32_t currentFrame) const;

    // Leaves the mask readable by the fragment shader of the composite pass.
    void endOutlineMaskRendering(const std::shared_ptr<CommandBuffer>& commandBuffer,
                                 uint32_t currentFrame) const;

    void beginRayTracingRendering(const std::shared_ptr<CommandBuffer>& commandBuffer,
                                  uint32_t currentFrame) const;

    // Leaves the traced color and depth readable by the fragment shader of the composite pass.
    void endRayTracingRendering(const std::shared_ptr<CommandBuffer>& commandBuffer,
                                uint32_t currentFrame) const;

  protected:
    static constexpr vk::ClearValue s_clearColor = vk::ClearColorValue(0.0f, 0.0f, 0.0f, 1.0f);
    // The picking image is an integer format, which a float clear color can't be used with.
    static constexpr vk::ClearValue s_clearMousePicking = vk::ClearColorValue(std::array<uint32_t, 4>{ 0, 0, 0, 0 });
    static constexpr vk::ClearValue s_clearMask = vk::ClearColorValue(std::array<uint32_t, 4>{0, 0, 0, 0});
    static constexpr vk::ClearValue s_clearDepth = vk::ClearDepthStencilValue{
      .depth = 1.0f,
      .stencil = 0
    };

    std::shared_ptr<LogicalDevice> m_logicalDevice;

    vk::CommandPool m_commandPool = nullptr;

    std::shared_ptr<const RenderTargetLayouts> m_layouts;

    vk::raii::DescriptorPool m_descriptorPool = nullptr;

    std::unique_ptr<DescriptorSet> m_offscreenImageDescriptorSet;

    std::unique_ptr<DescriptorSet> m_imGuiImageDescriptorSet;
    std::vector<vk::DescriptorImageInfo> m_imGuiImageInfos;

    std::unique_ptr<DescriptorSet> m_outlineMaskDescriptorSet;
    std::vector<vk::DescriptorImageInfo> m_outlineMaskImageInfos;

    std::unique_ptr<DescriptorSet> m_rayTracingImagesDescriptorSet;
    std::vector<std::array<vk::DescriptorImageInfo, 2>> m_rayTracingImageInfos;

    std::unique_ptr<DescriptorSet> m_rayTracingOutputDescriptorSet;

    vk::Extent2D m_extent{0, 0};

    // Depth, plus stencil when the depth format has it
    vk::ImageAspectFlags m_depthAspectMask;

    std::vector<ImageResource> m_offscreenColorImageResources;
    std::vector<ImageResource> m_offscreenDepthImageResources;
    std::vector<ImageResource> m_offscreenResolveImageResources;

    std::vector<ImageResource> m_offscreenRayTracingImageResources;
    std::vector<ImageResource> m_offscreenRayTracingDepthImageResources;

    std::vector<ImageResource> m_mousePickingColorImageResources;
    std::vector<ImageResource> m_mousePickingDepthImageResources;

    std::vector<ImageResource> m_outlineMaskImageResources;

    void createDescriptorPool();

    void createOffscreenImageDescriptorSet();

    void createImGuiImageDescriptorSet();

    void createOutlineMaskDescriptorSet();

    void createRayTracingImagesDescriptorSet();

    void createRayTracingOutputDescriptorSet();

    void createOffscreenImageResources(vk::Extent2D extent);

    void createMousePickingImageResources(vk::Extent2D extent);

    void createOutlineMaskImageResources(vk::Extent2D extent);
  };

} // namespace vke

#endif //VKE_RENDERTARGET_H
