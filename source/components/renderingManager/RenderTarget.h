#ifndef VKE_RENDERTARGET_H
#define VKE_RENDERTARGET_H

#include "ImageResource.h"
#include "PostChain.h"
#include "PostProcess.h"
#include "components/logicalDevice/MemoryRecovery.h"
#include "components/logicalDevice/PooledMemory.h"
#include "components/pipelines/descriptorSets/DescriptorSet.h"
#include <vulkan/vulkan_raii.hpp>
#include <array>
#include <memory>
#include <optional>
#include <vector>

namespace vke {

  class BloomTarget;
  class CommandBuffer;
  class FogTarget;
  class GBufferTarget;
  class LogicalDevice;
  class RenderTargetLayouts;
  class TemporalTarget;
  class VelocityTarget;

  // The images one view renders into and the descriptor sets that bind them, per frame in flight. It also owns the
  // view's exposure state: one histogram and one exposure buffer, shared by the frames in flight (the GPU reads and
  // writes them in submission order, behind barriers). A new target, as after a view's extent changes, starts the
  // adaptation over; a swapchain rebuild does not touch the target. It owns no images
  // until recreateImageResources gives it an extent. The images are created in UNDEFINED, without a queue submission;
  // each begin function brings the images it uses to their layout. Once it has images it is not resized while frames
  // in flight may use it: the view builds a new target and retires this one whole (as when the view is destroyed), so
  // every member must be destroyable on the device's own schedule, without anything else outliving it.
  class RenderTarget {
  public:
    RenderTarget(std::shared_ptr<LogicalDevice> logicalDevice,
                 vk::CommandPool commandPool,
                 std::shared_ptr<const RenderTargetLayouts> layouts);

    [[nodiscard]] ImageResource& getOffscreenResolveImageResource(uint32_t currentFrame);

    // The 8-bit image the post chain ends in
    [[nodiscard]] ImageResource& getDisplayImageResource(uint32_t currentFrame);

    [[nodiscard]] ImageResource& getOffscreenRayTracingImageResource(uint32_t currentFrame);

    [[nodiscard]] ImageResource& getOffscreenRayTracingDepthImageResource(uint32_t currentFrame);

    [[nodiscard]] ImageResource& getMousePickingColorImageResource(uint32_t currentFrame);

    // Samples the display image, for the swapchain blit
    [[nodiscard]] vk::DescriptorSet getOffscreenImageDescriptorSet(uint32_t currentFrame) const;

    // Samples the image a post pass reads. The ping-pong image exists only when the chain needs it, and the temporal
    // image (the history the frame's resolve wrote) only while the view holds a temporal target.
    [[nodiscard]] vk::DescriptorSet getPostSourceDescriptorSet(PostImage image,
                                                               uint32_t currentFrame) const;

    // The display image for ImGui::Image (RenderTargetLayouts::getImGuiImageDescriptorSetLayout)
    [[nodiscard]] vk::DescriptorSet getImGuiImageDescriptorSet(uint32_t currentFrame) const;

    [[nodiscard]] vk::DescriptorSet getOutlineMaskDescriptorSet(uint32_t currentFrame) const;

    // The traced color (binding 0) and depth (binding 1), for the composite pass.
    [[nodiscard]] vk::DescriptorSet getRayTracingImagesDescriptorSet(uint32_t currentFrame) const;

    // The same images as storage images, for the ray generation shader (set 2 of the ray tracing pipeline).
    [[nodiscard]] vk::DescriptorSet getRayTracingOutputDescriptorSet(uint32_t currentFrame) const;

    // The scene image, the histogram and the exposure (RenderTargetLayouts::getExposureDescriptorSetLayout)
    [[nodiscard]] vk::DescriptorSet getExposureDescriptorSet(uint32_t currentFrame) const;

    // Zeroes the histogram and the exposure the first time it records them, which also marks the exposure as not yet
    // measured, behind a barrier after the earlier reads of them, and returns true; later calls record nothing and
    // return false. Outside render passes, before the first exposure pass.
    bool zeroExposureBuffers(const std::shared_ptr<CommandBuffer>& commandBuffer);

    // 0 x 0 while it has no images. It must not be rendered or shown then, since its sets name none.
    [[nodiscard]] vk::Extent2D getExtent() const;

    // Records that a submitted frame left its finished image, shown at shownExtent, in the slot's display image
    void keepImage(uint32_t slot,
                   vk::Extent2D shownExtent);

    // The slot whose display image can still be shown at shownExtent. None before keepImage, once the images or the
    // scene pass's sample count have changed, or for another shown size.
    [[nodiscard]] std::optional<uint32_t> getKeptImage(vk::Extent2D shownExtent) const;

    // The next exposure pass starts from its own measurement, as a new target's first does
    void restartExposure();

    // Has the bloom images exactly while the view wants them (bloomActive): builds them the first time it does, and
    // hands them to the device's deferred destruction queue when it stops. Before the frame is recorded, since
    // recording binds their sets. The target must be sized to build them.
    void setBloomWanted(bool wanted);

    // Null while no bloom is wanted
    [[nodiscard]] const BloomTarget* getBloomTarget() const;

    // Has the velocity images exactly while the view wants them (velocityWanted): builds them the first time it does,
    // starting its motion history, and hands them to the device's deferred destruction queue when it stops. Before the
    // frame is recorded, since recording binds their set. The target must be sized to build them.
    void setVelocityWanted(bool wanted);

    // Null while no velocity is wanted. The view's motion history is part of it.
    [[nodiscard]] VelocityTarget* getVelocityTarget() const;

    // Has the G-buffer images exactly while the view wants them (gbufferWanted): builds them the first time it does and
    // hands them to the device's deferred destruction queue when it stops. After setVelocityWanted, which must want the
    // velocity images then, since the G-buffer shares them. Before the frame is recorded. The target must be sized to
    // build them.
    void setGBufferWanted(bool wanted);

    // Null while no G-buffer is wanted
    [[nodiscard]] const GBufferTarget* getGBufferTarget() const;

    // Has the temporal history exactly while the view wants it (taaActive and no debug view): builds it the first time
    // it does, with an invalid history, and hands it to the device's deferred destruction queue when it stops. Before
    // the frame is recorded, since recording binds its sets. The target must be sized to build it.
    void setTemporalWanted(bool wanted);

    // Null while no temporal anti-aliasing is wanted. The history's state (jitter phase, validity) is part of it.
    [[nodiscard]] TemporalTarget* getTemporalTarget() const;

    // Has the fog's volumes and sets exactly while the view wants them (fogActive and no debug view): builds them the
    // first time it does and hands them to the device's deferred destruction queue when it stops. After
    // setVelocityWanted, since fog reads the prepass depth. Before the frame is recorded. The target must be sized to
    // build them.
    void setFogWanted(bool wanted,
                      FogDetail detail);

    // Null while no fog is wanted
    [[nodiscard]] FogTarget* getFogTarget() const;

    // The debug view the post chain shows, as collectRenderedViews left it (not the live settings), so the chain and
    // the images it reads agree.
    void setDebugView(PostDebugView debugView);

    [[nodiscard]] PostDebugView getDebugView() const;

    // Whether the view's frame lights its G-buffer in a deferred lighting pass, decided with the images it holds
    void setDeferred(bool deferred);

    [[nodiscard]] bool isDeferred() const;

    // Whether the scene pass's images have another sample count than LogicalDevice::getSceneSampleCount, or are missing
    [[nodiscard]] bool needsNewSceneAttachments() const;

    // Retires the scene pass's color and depth images and makes them again with that count. The scene image, which the
    // descriptor sets name, stays. A throw leaves the target without them: it must not be drawn until a call succeeds.
    // Only before the frame being recorded has used them.
    void recreateSceneAttachments();

    // Rebuilds the images and rewrites the sets of every frame in flight, so no command buffer may be using them: a
    // target in use is replaced instead (View::resizeRenderTarget). The bloom, velocity, G-buffer, temporal and fog
    // images are dropped, to be built again at the new size by their set...Wanted functions. A throw leaves no images
    // and an extent of 0 x 0.
    void recreateImageResources(vk::Extent2D extent,
                                MemoryRecovery recovery);

    // The scene pass, cleared, resolving into the scene image as it ends
    void beginOffscreenRendering(const std::shared_ptr<CommandBuffer>& commandBuffer,
                                 uint32_t currentFrame) const;

    // The scene pass in two parts, for a view with fog: the first keeps its color and depth and resolves nothing, and
    // the caller ends it with endRendering; the second loads both, resolves and ends with endOffscreenRendering
    void beginOpaqueRendering(const std::shared_ptr<CommandBuffer>& commandBuffer,
                              uint32_t currentFrame) const;

    void resumeOffscreenRendering(const std::shared_ptr<CommandBuffer>& commandBuffer,
                                  uint32_t currentFrame) const;

    void endOffscreenRendering(const std::shared_ptr<CommandBuffer>& commandBuffer,
                               uint32_t currentFrame) const;

    // Renders one post pass into destination, whose contents are discarded.
    void beginPostRendering(const std::shared_ptr<CommandBuffer>& commandBuffer,
                            uint32_t currentFrame,
                            PostImage destination) const;

    // Leaves the destination readable by the fragment shader of the next pass, ImGui or the swapchain blit.
    void endPostRendering(const std::shared_ptr<CommandBuffer>& commandBuffer,
                          uint32_t currentFrame,
                          PostImage destination) const;

    void beginMousePickingRendering(const std::shared_ptr<CommandBuffer>& commandBuffer,
                                    uint32_t currentFrame) const;

    void beginOutlineMaskRendering(const std::shared_ptr<CommandBuffer>& commandBuffer,
                                   uint32_t currentFrame) const;

    // Leaves the mask readable by the fragment shader of the composite pass.
    void endOutlineMaskRendering(const std::shared_ptr<CommandBuffer>& commandBuffer,
                                 uint32_t currentFrame) const;

    // writeStage is what traces into the images: the ray tracing pipeline, or compute with ray queries
    void beginRayTracingRendering(const std::shared_ptr<CommandBuffer>& commandBuffer,
                                  uint32_t currentFrame,
                                  vk::PipelineStageFlags2 writeStage) const;

    // Leaves the traced color and depth readable by the fragment shader of the composite pass.
    void endRayTracingRendering(const std::shared_ptr<CommandBuffer>& commandBuffer,
                                uint32_t currentFrame,
                                vk::PipelineStageFlags2 writeStage) const;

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

    // Samples the display image
    std::unique_ptr<DescriptorSet> m_offscreenImageDescriptorSet;

    std::unique_ptr<DescriptorSet> m_sceneImageDescriptorSet;
    std::unique_ptr<DescriptorSet> m_pingPongImageDescriptorSet;

    std::unique_ptr<DescriptorSet> m_imGuiImageDescriptorSet;
    std::vector<vk::DescriptorImageInfo> m_imGuiImageInfos;

    std::unique_ptr<DescriptorSet> m_outlineMaskDescriptorSet;
    std::vector<vk::DescriptorImageInfo> m_outlineMaskImageInfos;

    std::unique_ptr<DescriptorSet> m_rayTracingImagesDescriptorSet;
    std::vector<std::array<vk::DescriptorImageInfo, 2>> m_rayTracingImageInfos;

    std::unique_ptr<DescriptorSet> m_rayTracingOutputDescriptorSet;

    std::unique_ptr<DescriptorSet> m_exposureDescriptorSet;

    // Each memory is declared before its buffer, so the buffer is destroyed first
    PooledMemory m_histogramMemory;
    vk::raii::Buffer m_histogramBuffer = nullptr;
    PooledMemory m_exposureMemory;
    vk::raii::Buffer m_exposureBuffer = nullptr;
    std::array<vk::DescriptorBufferInfo, 2> m_exposureBufferInfos;
    bool m_exposureBuffersZeroed = false;

    // Null unless the view has bloom; shared so the device can retire it alone
    std::shared_ptr<BloomTarget> m_bloomTarget;

    // Null unless the view wants velocity; shared so the device can retire it alone
    std::shared_ptr<VelocityTarget> m_velocityTarget;

    // Null unless the view wants a G-buffer; shared so the device can retire it alone
    std::shared_ptr<GBufferTarget> m_gbufferTarget;

    // Null unless the view has temporal anti-aliasing; shared so the device can retire it alone
    std::shared_ptr<TemporalTarget> m_temporalTarget;

    // Null unless the view has fog; shared so the device can retire it alone
    std::shared_ptr<FogTarget> m_fogTarget;

    PostDebugView m_debugView = PostDebugView::none;

    bool m_deferred = false;

    vk::Extent2D m_extent{0, 0};

    std::optional<uint32_t> m_keptImage;
    vk::Extent2D m_keptShownExtent{0, 0};

    // Depth, plus stencil when the depth format has it
    vk::ImageAspectFlags m_depthAspectMask;

    // The samples of the two vectors below. With one, the scene pass draws into the resolve image and the color vector
    // is empty.
    vk::SampleCountFlagBits m_sceneSampleCount = vk::SampleCountFlagBits::e1;
    std::vector<ImageResource> m_offscreenColorImageResources;
    std::vector<ImageResource> m_offscreenDepthImageResources;
    std::vector<ImageResource> m_offscreenResolveImageResources;

    std::vector<ImageResource> m_pingPongImageResources;
    std::vector<ImageResource> m_displayImageResources;

    std::vector<ImageResource> m_offscreenRayTracingImageResources;
    std::vector<ImageResource> m_offscreenRayTracingDepthImageResources;

    std::vector<ImageResource> m_mousePickingColorImageResources;
    std::vector<ImageResource> m_mousePickingDepthImageResources;

    std::vector<ImageResource> m_outlineMaskImageResources;

    // How one part of the scene pass treats its attachments
    struct ScenePass {
      vk::AttachmentLoadOp loadOp;
      vk::AttachmentStoreOp depthStoreOp;
      bool resolves;
    };

    [[nodiscard]] bool isMultisampled() const;

    // What the scene pass draws into
    [[nodiscard]] const ImageResource& sceneColorImage(uint32_t currentFrame) const;

    void createSceneAttachments(vk::Extent2D extent,
                                MemoryRecovery recovery);

    [[nodiscard]] vk::ImageMemoryBarrier2 resolveDiscardBarrier(uint32_t currentFrame) const;

    // Brings the attachments a pass clears to their layouts, and the resolve image where the pass resolves
    void clearSceneAttachments(const std::shared_ptr<CommandBuffer>& commandBuffer,
                               uint32_t currentFrame,
                               const std::optional<vk::ImageMemoryBarrier2>& resolveImageBarrier) const;

    void beginScenePass(const std::shared_ptr<CommandBuffer>& commandBuffer,
                        uint32_t currentFrame,
                        const ScenePass& pass) const;

    void createDescriptorPool();

    void createOffscreenImageDescriptorSet();

    void createPostImageDescriptorSets();

    void createImGuiImageDescriptorSet();

    void createOutlineMaskDescriptorSet();

    void createRayTracingImagesDescriptorSet();

    void createRayTracingOutputDescriptorSet();

    void createExposureBuffers();

    void createExposureDescriptorSet();

    void updateExposureDescriptorSets();

    // Leaves the target with no images and an extent of 0 x 0
    void destroyImageResources();

    void createImageResources(vk::Extent2D extent,
                              MemoryRecovery recovery);

    void createOffscreenImageResources(vk::Extent2D extent,
                                       MemoryRecovery recovery);

    void createRayTracingImageResources(vk::Extent2D extent,
                                        MemoryRecovery recovery);

    // Drops the bloom, velocity, G-buffer, temporal and fog images, which their set...Wanted functions build again at
    // the new size
    void resetOptionalTargets();

    void createPostImageResources(vk::Extent2D extent,
                                  MemoryRecovery recovery);

    void updateOffscreenImageDescriptorSets();

    void updateOutlineMaskDescriptorSets();

    void updateRayTracingImagesDescriptorSets();

    void updateRayTracingOutputDescriptorSets();

    [[nodiscard]] const ImageResource& getPostImageResource(PostImage image,
                                                            uint32_t currentFrame) const;

    void createMousePickingImageResources(vk::Extent2D extent,
                                          MemoryRecovery recovery);

    void createOutlineMaskImageResources(vk::Extent2D extent,
                                         MemoryRecovery recovery);
  };

} // namespace vke

#endif //VKE_RENDERTARGET_H
