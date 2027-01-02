#ifndef VKE_RENDERINGMANAGER_H
#define VKE_RENDERINGMANAGER_H

#include "LevelOfDetail.h"
#include "PoseUpdateRate.h"
#include "Multisampling.h"
#include "View.h"
#include "ViewRules.h"
#include "renderer3D/RayQueryShading.h"
#include "utilities/EventSystem.h"
#include "components/lighting/lights/LightTiles.h"
#include "components/lighting/lights/ShadowImpact.h"
#include "components/logicalDevice/DeviceObject.h"
#include "components/window/PresentMode.h"
#include "utilities/FrameLimiter.h"
#include <vulkan/vulkan_raii.hpp>
#include <chrono>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace vke {

  class AssetManager;
  class CommandBuffer;
  class DescriptorSet;
  class FrameScheduler;
  class JobPool;
  struct FramebufferResizeEvent;
  struct RenderInfo;
  class LightingManager;
  class LogicalDevice;
  class PipelineManager;
  struct VolumeView;
  enum class PipelineType;
  struct PostStep;
  class Profiler;
  class RenderTargetLayouts;
  class Renderer2D;
  class Renderer3D;
  class SecondaryCommandBuffer;
  class Surface;
  class SwapChain;
  class TemporalTarget;
  class Texture3D;
  class UploadQueue;
  class VelocityTarget;
  class Window;

  // After shutdown() it is inert: what needs the GPU or the swapchain throws std::logic_error, and the renderers and the
  // frame scheduler it handed out are shut down with it.
  class RenderingManager final : public DeviceObject {
  public:
    RenderingManager(std::shared_ptr<LogicalDevice> logicalDevice,
                     std::shared_ptr<Surface> surface,
                     std::shared_ptr<Window> window,
                     bool rayTracingEnabled,
                     bool mergeStaticShadowCasters,
                     PresentMode presentMode,
                     double frameRateLimit,
                     double volumeMeshMillisecondsPerFrame,
                     const std::shared_ptr<AssetManager>& assetManager,
                     std::shared_ptr<UploadQueue> uploadQueue);

    ~RenderingManager() override;

    void doRendering(const std::shared_ptr<PipelineManager>& pipelineManager,
                     const std::shared_ptr<LightingManager>& lightingManager,
                     uint32_t currentFrame);

    // Ends the frame an exception left, for VulkanEngine::render; what was submitted for it stays for createNewFrame.
    void abandonFrame();

    // Creates a view, which is rendered every frame from now on, in creation order. The engine creates none: an
    // application with an editor creates one per panel, a game one that fills the window. Call between frames (while
    // building the frame, before VulkanEngine::render()), never from inside rendering. Throws std::invalid_argument for an
    // empty name, a name a live view already has, or a second mainWindow view, and for a projection setProjectionParameters,
    // post process settings setPostProcessSettings or a sky setSkySettings reject.
    [[nodiscard]] std::shared_ptr<View> createView(ViewConfig config);

    // Stops rendering the view and retires its GPU resources through the deferred destruction queue, so the device is
    // never idled; the view is inert afterwards. Call between frames. Destroying null or a view that is not live is a
    // no-op.
    // createView and destroyView throw std::logic_error when called from an overlay callback, while views are laid out.
    void destroyView(const std::shared_ptr<View>& view);

    // The live views in creation order. The reference stays valid, but createView and destroyView change what it holds,
    // so iterate a copy to destroy views while iterating. An entry may be passed to destroyView directly.
    [[nodiscard]] const std::vector<std::shared_ptr<View>>& getViews() const;

    [[nodiscard]] vk::DescriptorSetLayout getOffscreenImageDescriptorSetLayout() const;

    [[nodiscard]] vk::DescriptorSetLayout getOutlineMaskDescriptorSetLayout() const;

    [[nodiscard]] vk::DescriptorSetLayout getRayTracingImagesDescriptorSetLayout() const;

    // Set 2 of the ray tracing pipeline: the view's traced color and depth as storage images.
    [[nodiscard]] vk::DescriptorSetLayout getRayTracingOutputDescriptorSetLayout() const;

    // Set 0 of the exposure pipelines and set 1 of the tonemap pipeline: a view's scene image, histogram and exposure.
    [[nodiscard]] vk::DescriptorSetLayout getExposureDescriptorSetLayout() const;

    // Set 0 of the velocity debug pipeline: a view's velocity (binding 0) and depth (binding 1) images
    [[nodiscard]] vk::DescriptorSetLayout getVelocityImagesDescriptorSetLayout() const;

    // Set 0 of the G-buffer debug pipeline: a view's color, specular, normal and depth images (bindings 0 to 3)
    [[nodiscard]] vk::DescriptorSetLayout getGBufferDescriptorSetLayout() const;

    [[nodiscard]] vk::DescriptorSetLayout getFogDescriptorSetLayout() const;

    [[nodiscard]] vk::Format getSwapChainImageFormat() const;

    // Returns false, leaving the swapchain for a later frame, while the window is minimized.
    bool recreateSwapChain();

    void createNewFrame() const;

    [[nodiscard]] std::shared_ptr<Renderer2D> getRenderer2D() const;

    [[nodiscard]] std::shared_ptr<Renderer3D> getRenderer3D() const;

    [[nodiscard]] std::shared_ptr<FrameScheduler> getFrameScheduler() const;

    // Frame timings and statistics (Profiler::getFrameStatistics); see docs/architecture/profiling.md.
    [[nodiscard]] std::shared_ptr<Profiler> getProfiler() const;

    [[nodiscard]] bool supportsRayTracing() const;

    void enableRayTracing();

    void disableRayTracing();

    [[nodiscard]] bool isRayTracingEnabled() const;

    // Whether ray traced shadows merge the casters that hold still (EngineConfig::Rendering::mergeStaticShadowCasters).
    // Safe between frames; takes effect from the next frame.
    void setStaticShadowCasterMerging(bool merges);

    [[nodiscard]] bool isStaticShadowCasterMergingEnabled() const;

    // Whether the particles of alpha blended systems are sorted per view (EngineConfig::Rendering::sortParticles). Off,
    // they are drawn in the simulation's order, no sort is recorded and the sort lists are given up. Safe between
    // frames; takes effect from the next frame.
    void setParticleSorting(bool sorts);

    [[nodiscard]] bool isParticleSortingEnabled() const;

    // How finely models are drawn (EngineConfig::Rendering::levelOfDetail). Safe between frames; takes effect from the
    // next frame. Turned on at runtime, the models loaded before get their levels over the following frames,
    // but for the skins of rigs, which stay whole.
    void setLevelOfDetail(const LevelOfDetail& levelOfDetail);

    [[nodiscard]] const LevelOfDetail& getLevelOfDetail() const;

    // How often small skinned rigs take a new pose (EngineConfig::Rendering::poseUpdateRate). Safe between frames; takes
    // effect from the next frame.
    void setPoseUpdateRate(const PoseUpdateRate& rate);

    [[nodiscard]] const PoseUpdateRate& getPoseUpdateRate() const;

    // The samples of the views' scene passes (EngineConfig::Rendering::multisampling). Safe between frames; takes
    // effect from the next frame, which makes the affected pipelines and images again. A count the device lacks falls
    // to the next lower one. Throws std::invalid_argument for an unknown value.
    void setMultisampling(Multisampling multisampling);

    [[nodiscard]] Multisampling getMultisampling() const;

    // The count in effect
    [[nodiscard]] vk::SampleCountFlagBits getSampleCount() const;

    // Sets the preferred present mode and returns the one expected to be used (see choosePresentMode), judged from the
    // surface support read at the last swapchain rebuild. Safe to call between frames; takes effect when the swapchain
    // is next rebuilt, normally at the start of the next frame. See docs/architecture/frame-pacing.md.
    PresentMode setPresentMode(PresentMode mode);

    // Caps the frame rate at the given frames per second; 0 = unlimited. Returns the cap now in effect: 0 when the
    // request was 0, negative, non-finite or too large to time. Safe between frames; takes effect from the next frame.
    // See docs/architecture/frame-pacing.md.
    double setFrameRateLimit(double framesPerSecond);

    [[nodiscard]] double getFrameRateLimit() const;

    // Bytes of mesh and texture data copied to the GPU per frame (EngineConfig::Rendering::uploadBytesPerFrame). Takes
    // effect from the next frame.
    void setUploadBytesPerFrame(uint64_t bytes);

    [[nodiscard]] uint64_t getUploadBytesPerFrame() const;

    // Milliseconds a frame spends creating volume surface meshes
    // (EngineConfig::Rendering::volumeMeshMillisecondsPerFrame). Takes effect from the next frame. Throws
    // std::invalid_argument unless finite and not negative.
    void setVolumeMeshTimeBudget(double millisecondsPerFrame);

    [[nodiscard]] double getVolumeMeshTimeBudget() const;

    // Appends the views with area, as laid out last frame, which order volume surfaces' first builds. While none has
    // any, every view, as if it had a common shape.
    void appendVolumeViews(std::vector<VolumeView>& out) const;

    // Sleeps then spins until the next frame may start; VulkanEngine::render calls it once per frame.
    void waitForFrameRateLimit();

    // The requested preference.
    [[nodiscard]] PresentMode getPresentMode() const;

    // The mode the current swapchain uses.
    [[nodiscard]] PresentMode getActivePresentMode() const;

    // As of the last swapchain rebuild.
    [[nodiscard]] const std::vector<PresentMode>& getSupportedPresentModes() const;

  protected:
    void destroyVulkanObjects() override;

  private:
    // Makes pipelines, so asks for the sample count they are made with first
    friend class PipelineManager;

    Multisampling m_multisampling = Multisampling::automatic;

    // The count the pipelines and every view's images were last all made with; none while a switch is incomplete
    std::optional<vk::SampleCountFlagBits> m_completedSampleCount;

    std::shared_ptr<Profiler> m_profiler;

    std::shared_ptr<FrameScheduler> m_frameScheduler;

    std::shared_ptr<UploadQueue> m_uploadQueue;

    std::shared_ptr<Surface> m_surface;

    std::shared_ptr<Window> m_window;

    std::shared_ptr<RenderTargetLayouts> m_renderTargetLayouts;

    // The tonemap dithers with it, and later fragment passes can share it: 64 x 64 x 1 texels of four independent blue
    // noise channels, in a set of one combined image sampler at binding 0. The set has the offscreen image layout, which
    // only the fragment stage may read. Never rewritten.
    vk::raii::DescriptorPool m_blueNoiseDescriptorPool = nullptr;
    std::shared_ptr<Texture3D> m_blueNoiseTexture;
    std::shared_ptr<DescriptorSet> m_blueNoiseDescriptorSet;

    // True while renderGuiViews iterates m_views
    bool m_layingOutViews = false;

    struct ViewLayoutGuard {
      explicit ViewLayoutGuard(bool& flag) : m_flag(flag) { m_flag = true; }
      ~ViewLayoutGuard() { m_flag = false; }
      ViewLayoutGuard(const ViewLayoutGuard&) = delete;
      ViewLayoutGuard& operator=(const ViewLayoutGuard&) = delete;
      bool& m_flag;
    };

    // Live views in creation order
    std::vector<std::shared_ptr<View>> m_views;

    // Scratch reused every frame: the views drawn this frame (those with area) with their cameras, and the flags the
    // picking view is chosen from
    std::vector<View*> m_renderedViews;
    std::vector<RenderInfo> m_viewInfos;
    std::vector<ViewFrameFlags> m_viewFlags;
    // The rendered views' cameras, which the shadow maps are chosen for
    std::vector<CameraView> m_cameraViews;

    // The rendered views that read light tiles this frame, by index, and their cameras in the same order
    std::vector<size_t> m_lightTileViews;
    std::vector<LightTileCamera> m_lightTileCameras;

    vk::raii::CommandPool m_commandPool = nullptr;

    std::shared_ptr<CommandBuffer> m_offscreenCommandBuffer;

    std::shared_ptr<CommandBuffer> m_swapchainCommandBuffer;

    // One for each view of the most views recorded apart in a frame so far, by index in m_renderedViews; the views' work
    // is split among threads, so each has its own
    std::vector<std::shared_ptr<SecondaryCommandBuffer>> m_viewCommandBuffers;

    // The engine's pool, which records the views; weak, as the asset manager holds it
    std::weak_ptr<JobPool> m_jobPool;

    std::shared_ptr<SwapChain> m_swapChain;

    bool m_framebufferResized = false;

    std::shared_ptr<Renderer2D> m_renderer2D;

    std::shared_ptr<Renderer3D> m_renderer3D;

    EventListener<FramebufferResizeEvent> m_framebufferResizeEventListener;

    bool m_rayTracingEnabled;
    bool m_mergesStaticShadowCasters;

    // What ray traced views are drawn with where they can be (VKE_RAY_QUERY_SHADING and VKE_RAY_QUERY_PRIMARY)
    RayTracedPath m_requestedRayTracedPath;

    PresentMode m_presentModePreference;

    FrameLimiter m_frameLimiter;

    double m_volumeMeshMilliseconds = 0.0;

    // Counts doRendering calls
    uint64_t m_frameIndex = 0;
    // Set by the first application view, whose placeholders may outlive it in a draw list
    bool m_hasApplicationViews = false;

    // The seconds since the previous doRendering, at most a quarter of a second, 0 for the first
    std::chrono::steady_clock::time_point m_lastFrameStart;
    bool m_hasLastFrame = false;
    float m_frameSeconds = 0.0f;

    std::vector<PresentMode> m_supportedPresentModes;

    [[nodiscard]] bool isMinimized() const;

    // Puts the sample count the choice means now on the device, the scene pipelines (null before there are any) and the
    // views' images, before the frame records anything. After a throw the next call does all of it again.
    void updateSampleCount(PipelineManager* pipelineManager);

    void renderWithoutSwapchain(const std::shared_ptr<PipelineManager>& pipelineManager,
                                const std::shared_ptr<LightingManager>& lightingManager,
                                uint32_t currentFrame);

    // Lays out every view: the ImGui window of each imGuiWindow view, the main window view's input and overlay, and
    // then the images the application placed.
    void renderGuiViews(uint32_t currentFrame);

    // Releases the images of views not laid out this frame whose resolution has changed
    void releaseHiddenViewImages() const;

    void renderGuiMainWindowView(View& view,
                                 uint32_t currentFrame);

    void renderGuiWindowView(View& view,
                             uint32_t currentFrame);

    // Sizes a view the application placed in this ImGui frame, and hides one it did not
    void layOutApplicationView(View& view,
                               uint32_t currentFrame);

    // Puts the views' descriptor sets in place of the placeholders in ImGui's draw lists, and draws nothing where there
    // is no image (a hidden or destroyed view). Every frame whose ImGui draws are recorded passes here first.
    void resolveViewImagePlaceholders() const;

    // Shown pixels per unit of the 2D pass's coordinate space, in a window of this framebuffer scale
    [[nodiscard]] float pixelsPer2DUnit(float framebufferScale) const;

    // Whether a view is running its overlay, or the views are being laid out, when the list must not change
    [[nodiscard]] bool isViewListLocked() const;

    // Gives the view's target images of the size rendered for the shown one, which is not zero, without idling the device
    // (View::resizeRenderTarget), and decides whether this frame renders it or shows the image it has. Returns whether
    // the view can be shown, which it can't without memory for its images.
    [[nodiscard]] bool resizeView(View& view,
                                  vk::Extent2D shown,
                                  uint32_t currentFrame) const;

    void recordOffscreenCommandBuffer(const std::shared_ptr<PipelineManager>& pipelineManager,
                                      const std::shared_ptr<LightingManager>& lightingManager,
                                      uint32_t currentFrame);

    // Prepares the light tiles of the views that read them this frame, which draw something lit that walks them or show a
    // light tile debug view, and gives each its first word. After updateSceneData, whose draw lists say which draw lit
    // surfaces, and before anything of the frame binds the lighting set. No such view, no work, and in time the buffers
    // are given up.
    void prepareLightTiles(LightingManager& lightingManager,
                           uint32_t currentFrame);

    // The camera a view's light tiles are built for, which with fog holds the froxels' sample points too
    [[nodiscard]] LightTileCamera lightTileCamera(size_t viewIndex) const;

    // The set a post pass reads, and the constants of the passes that are debug views of other images
    void bindPostPassInput(size_t viewIndex,
                           const PostStep& step,
                           PipelineType pipelineType,
                           const std::shared_ptr<PipelineManager>& pipelineManager) const;

    // Binds the G-buffer debug pass's set and pushes its constants
    void recordGBufferDebug(size_t viewIndex,
                            const std::shared_ptr<PipelineManager>& pipelineManager) const;

    void recordLightTileDebug(size_t viewIndex,
                              const std::shared_ptr<PipelineManager>& pipelineManager,
                              const std::shared_ptr<LightingManager>& lightingManager) const;

    // Chooses and writes the frame's lights for the cameras in m_viewInfos
    void updateLighting(LightingManager& lightingManager,
                        uint32_t currentFrame);

    // Fills m_renderedViews and m_viewInfos with the views this frame renders; returns whether there are any.
    [[nodiscard]] bool collectRenderedViews(uint32_t currentFrame,
                                            const LightingManager& lightingManager);

    // How a ray traced view is drawn this frame, printed when it changes
    [[nodiscard]] RayTracedChoice chooseViewRayTracedPath(View& view,
                                                        const LightingManager& lightingManager) const;

    // Restarts what the view keeps from one frame to the next when it did not render in the last one, or that one was
    // never submitted. Once per frame that renders it, before prepareViewTarget.
    void restartAfterGap(View& view) const;

    // Makes the view's target hold exactly what the view's settings ask of this frame (bloom images, velocity images,
    // the G-buffer, the temporal history, the debug view the post chain shows) and applies a pending
    // View::resetMotionHistory
    void prepareViewTarget(View& view,
                           bool rendered,
                           RayTracedPath rayPath) const;

    [[nodiscard]] static bool hasFog(const RenderInfo& info);

    // What a view's frame takes from the images its target holds
    static void setTargetInfo(RenderInfo& info,
                              const RenderTarget& target);

    // Marks info as recording a velocity prepass, with the previous view-projection from the target's motion history,
    // when the view has velocity images
    static void setVelocityInfo(RenderInfo& info,
                                VelocityTarget* velocityTarget);

    // Gives info the jitter of the frame from the target's history, and moves the history on, when the view has one
    static void setTemporalInfo(RenderInfo& info,
                                TemporalTarget* temporalTarget);

    // Whether this frame draws shadow maps, for the views in m_viewInfos. Lights are lent maps only then.
    [[nodiscard]] bool drawsShadowMaps() const;

    // Whether a view of m_viewInfos wants the directional lights' shadows, so that their maps are kept
    [[nodiscard]] bool keepsDirectionalShadowMaps() const;

    // The shadow maps every view shares, which a traced frame does not render
    void recordSharedShadowMaps(const std::shared_ptr<PipelineManager>& pipelineManager,
                                const std::shared_ptr<LightingManager>& lightingManager,
                                uint32_t currentFrame) const;

    // Records everything the rendered views share, then each view's passes
    void recordViews(const std::shared_ptr<PipelineManager>& pipelineManager,
                     const std::shared_ptr<LightingManager>& lightingManager,
                     uint32_t currentFrame);

    // Each rendered view's passes, in order: on this thread, or on several when that is faster
    void recordEachView(size_t pickingIndex,
                        bool traced,
                        const std::shared_ptr<PipelineManager>& pipelineManager,
                        const std::shared_ptr<LightingManager>& lightingManager,
                        uint32_t currentFrame);

    // Makes what recording the views would otherwise create or change, and everything they share, before any is recorded
    void prepareViewRecording(bool traced,
                              PipelineManager& pipelineManager,
                              uint32_t currentFrame);

    // The pool to record the views on, null when one thread is as fast or their order matters
    [[nodiscard]] std::shared_ptr<JobPool> chooseViewRecordingPool() const;

    // Points each view at a command buffer of its own, set to the frame
    void assignViewCommandBuffers(uint32_t currentFrame);

    // Several threads may each record a view of the frame at once, so it changes only what belongs to its view, and to
    // the picking view the mouse picker.
    void recordView(size_t viewIndex,
                    bool picking,
                    bool traced,
                    const std::shared_ptr<PipelineManager>& pipelineManager,
                    const std::shared_ptr<LightingManager>& lightingManager);

    // The view's G-buffer pass, before its scene pass. Only for a view whose RenderInfo::gbuffer was set.
    void recordViewGBuffer(size_t viewIndex,
                           const std::shared_ptr<PipelineManager>& pipelineManager);

    // The view's velocity pass: before its scene pass without a G-buffer, and after it with one. Only for a view whose
    // RenderInfo::velocity was set.
    void recordViewVelocity(size_t viewIndex,
                            const std::shared_ptr<PipelineManager>& pipelineManager);

    // In the picking view only
    void recordViewPicking(size_t viewIndex,
                           const std::shared_ptr<PipelineManager>& pipelineManager);

    // The view's scene pass with the passes into its velocity, depth and G-buffer images around it
    void recordViewScene(size_t viewIndex,
                         bool traced,
                         const std::shared_ptr<PipelineManager>& pipelineManager,
                         const std::shared_ptr<LightingManager>& lightingManager);

    // The traced image composited or the raster scene. Without fog it goes on to the draws that blend and the overlays;
    // with fog the pass holds only what is opaque, and recordViewFoggedPass follows the fog's volumes
    void recordViewScenePass(size_t viewIndex,
                             bool traced,
                             const std::shared_ptr<PipelineManager>& pipelineManager,
                             const std::shared_ptr<LightingManager>& lightingManager);

    // The scene pass's surfaces, everything in it that does not blend
    void recordSceneSurfaces(size_t viewIndex,
                             bool traced,
                             const std::shared_ptr<PipelineManager>& pipelineManager,
                             const std::shared_ptr<LightingManager>& lightingManager);

    // In a view with fog, the rest of the scene pass: the fog blended over what is opaque, then the draws that blend,
    // which take the fog at their own depth, and the overlays
    void recordViewFoggedPass(size_t viewIndex,
                              const std::shared_ptr<PipelineManager>& pipelineManager);

    // What blends over the opaque scene, then the overlays
    void recordSceneBlends(size_t viewIndex,
                           const std::shared_ptr<PipelineManager>& pipelineManager);

    // The post chain over the view's scene color, ending in its display image: the exposure, then the chain's passes,
    // with the temporal resolve and the bloom when the view's target holds their images (as collectRenderedViews left it)
    void recordViewPost(size_t viewIndex,
                        const std::shared_ptr<PipelineManager>& pipelineManager,
                        const std::shared_ptr<LightingManager>& lightingManager);

    // The compute passes of the view's volumetric fog; recorded only when the view's target holds fog. traced is
    // whether the frame has a TLAS, whose ray queries then shadow the fog
    void recordViewFog(size_t viewIndex,
                       bool traced,
                       const std::shared_ptr<PipelineManager>& pipelineManager,
                       const std::shared_ptr<LightingManager>& lightingManager);

    // The view's temporal resolve: the chain's image, the history and the velocity images into the history's other
    // image, which the rest of the chain reads
    void recordViewTemporal(size_t viewIndex,
                            const PostStep& step,
                            const std::shared_ptr<PipelineManager>& pipelineManager);

    // One pass of the chain that is not a side or temporal pass: begins its destination, draws the fullscreen triangle
    // with the pass's pipeline, ends it. bloomed: the chain has a bloom, which the tonemap composites.
    void recordViewPostPass(size_t viewIndex,
                            const PostStep& step,
                            bool bloomed,
                            const std::shared_ptr<PipelineManager>& pipelineManager,
                            const std::shared_ptr<LightingManager>& lightingManager);

    // The view's histogram and average passes, recorded in the post chain only for an automatic exposure
    void recordViewExposure(size_t viewIndex,
                            const std::shared_ptr<PipelineManager>& pipelineManager);

    // The view's bloom, from the image the step reads, recorded in the post chain only when the view has bloom
    void recordViewBloom(size_t viewIndex,
                         const PostStep& step,
                         const std::shared_ptr<PipelineManager>& pipelineManager);

    // The exposure, blue noise and bloom sets and the push constants of the tonemap pass the pipeline is bound for
    void recordTonemapState(size_t viewIndex,
                            bool bloomed,
                            const std::shared_ptr<PipelineManager>& pipelineManager);

    // Updates m_frameSeconds, once per doRendering
    void measureFrameSeconds();

    // What follows the view's own geometry in its scene pass, whether it was rasterized or traced
    void recordSceneOverlays(size_t viewIndex,
                             const std::shared_ptr<PipelineManager>& pipelineManager);

    void recordSwapchainCommandBuffer(const std::shared_ptr<PipelineManager>& pipelineManager,
                                      uint32_t currentFrame,
                                      uint32_t imageIndex) const;

    void createCommandPool();

    void createBlueNoise();
  };

} // namespace vke

#endif //VKE_RENDERINGMANAGER_H
