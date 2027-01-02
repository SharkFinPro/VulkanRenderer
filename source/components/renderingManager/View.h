#ifndef VKE_VIEW_H
#define VKE_VIEW_H

#include "PostProcess.h"
#include "RenderResolution.h"
#include "Sky.h"
#include "ViewMask.h"
#include "ViewRules.h"
#include "renderer3D/RayQueryShading.h"
#include "components/logicalDevice/DeviceObject.h"
#include "components/logicalDevice/MemoryRetry.h"
#include "utilities/SubmissionWatch.h"
#include <glm/mat4x4.hpp>
#include <glm/vec3.hpp>
#include <vulkan/vulkan_raii.hpp>
#include <functional>
#include <memory>
#include <optional>
#include <string>

struct ImDrawList;

namespace vke {

  class Camera;
  class RenderTarget;
  class RenderTargetLayouts;

  // Where a view's image sits, in ImGui screen coordinates (the space ImGui::GetIO().MousePos uses).
  struct ViewRect {
    float x = 0.0f;
    float y = 0.0f;
    float width = 0.0f;
    float height = 0.0f;
  };

  using ViewOverlayCallback = std::function<void(ImDrawList* drawList, const ViewRect& rect)>;

  struct ViewConfig {
    // Unique among live views; the ImGui window title.
    std::string name = "Scene View";
    ViewPresentation presentation = ViewPresentation::imGuiWindow;
    // When the view renders (View::setRendering). createView throws std::invalid_argument for an unknown value.
    ViewRendering rendering = ViewRendering::everyFrame;
    // A built-in free-fly camera the engine drives from this view's input each frame and copies into the view's pose.
    // Null: the application sets the pose with View::setCameraParameters. One camera may drive several views.
    std::shared_ptr<Camera> camera;
    float fieldOfViewDegrees = 45.0f;
    float nearPlane = 0.1f;
    float farPlane = 1000.0f;
    // Whether Renderer2D's submissions are drawn over this view
    bool draws2D = true;
    // Whether the view draws the directional lights' shadow cascades (View::setDirectionalShadows)
    bool directionalShadows = true;
    // Whether the view draws the grid while the renderer draws one (View::setDrawsGrid)
    bool drawsGrid = true;
    // Deferred or forward shading (View::setShading). createView throws std::invalid_argument for an unknown value.
    ViewShading shading = ViewShading::deferred;
    // The tonemapping operator and exposure (View::setPostProcessSettings); the defaults show the scene unscaled,
    // clamped and dithered. createView throws std::invalid_argument unless isValidPostProcessSettings.
    PostProcessSettings postProcess;
    // The background behind the scene (View::setSkySettings); the defaults are a clear day. createView throws
    // std::invalid_argument unless isValidSkySettings.
    SkySettings sky;
    // How large the image is rendered (View::setRenderResolution); the default is the shown size. createView throws
    // std::invalid_argument unless isValidRenderResolution.
    RenderResolution resolution;
  };

  // One image of the 3D scene from one camera, shown in an ImGui window, where the application places it or over the
  // main window, and rendered every frame or on request.
  // The application creates views with RenderingManager::createView and destroys them with destroyView, between frames.
  // After shutdown, or destroyView, it is inert: the getters of its state still work and what needs the GPU throws
  // std::logic_error.
  class View final : public DeviceObject {
  public:
    // Create views with RenderingManager::createView, which checks the config.
    View(std::shared_ptr<LogicalDevice> logicalDevice,
         ViewConfig config,
         uint32_t slot,
         vk::CommandPool commandPool,
         std::shared_ptr<const RenderTargetLayouts> layouts);

    ~View() override;

    [[nodiscard]] const std::string& getName() const;

    [[nodiscard]] ViewPresentation getPresentation() const;

    // For an application presentation: submits the image and its input to the current ImGui window, between the
    // application's Begin and End, while it builds its GUI (between render() calls). The size is in ImGui units; a side
    // of 0 or less takes the content region left, and one that is not finite throws std::invalid_argument. The image's
    // button is the last item afterwards, for ImGui::IsItemHovered and IsItemActive, and the overlay has run, with the
    // window's draw list. A view not placed in a frame, or placed with no room or in a collapsed window, is hidden in
    // it. Throws std::logic_error for another presentation, after shutdown, and for a second call in one ImGui frame.
    void drawImage(float width = 0.0f,
                   float height = 0.0f);

    // An on request view that is shown renders only in requested frames, or when its image is missing or no longer
    // matches (another size or sample count), or a MousePicker::requestPick waits with the cursor over it; otherwise it
    // records nothing and keeps showing its last image. Changes to its camera, settings or the scene, ray tracing on or
    // off included, render nothing by themselves. Its picking image and hover results are drawn only in frames it
    // renders. After a frame it skipped, motion, temporal history and automatic exposure start over. Takes effect from
    // the next render().
    void setRendering(ViewRendering rendering);

    [[nodiscard]] ViewRendering getRendering() const;

    // The next frames the view is shown in render it: at least this many, not added to what is already requested. A
    // hidden view keeps the request. Ignored while rendering every frame.
    void requestRender(uint32_t frames = 1);

    // How many frames have rendered this view
    [[nodiscard]] uint64_t getRenderedFrameCount() const;

    // The mask naming this view alone, for the render submissions' viewMask. A slot is reused by a view created after
    // this one is destroyed, so don't keep a destroyed view's mask.
    [[nodiscard]] ViewMask getViewMask() const;

    void setCameraParameters(glm::vec3 position,
                             const glm::mat4& viewMatrix);

    // Vertical field of view in degrees. Throws std::invalid_argument unless all values are finite, 0 < fov < 180 and
    // 0 < near < far. Raster geometry and ray-traced camera rays are both cut at nearPlane and farPlane.
    void setProjectionParameters(float fieldOfViewDegrees,
                                 float nearPlane,
                                 float farPlane);

    // The camera the engine drives this view from, or null (see ViewConfig::camera).
    void setCamera(std::shared_ptr<Camera> camera);

    [[nodiscard]] std::shared_ptr<Camera> getCamera() const;

    [[nodiscard]] glm::vec3 getCameraPosition() const;

    [[nodiscard]] glm::mat4 getViewMatrix() const;

    [[nodiscard]] float getFieldOfView() const;

    [[nodiscard]] float getNearPlane() const;

    [[nodiscard]] float getFarPlane() const;

    // How the view's HDR scene color becomes its image: the tonemapping operator, the manual or automatic exposure and
    // the bloom. Takes effect from the next frame. Automatic exposure costs a histogram pass over every second texel
    // and an average pass per frame; a manual one records no pass, barrier or buffer write (the target still holds the
    // two small exposure buffers and a descriptor set per frame). A new extent builds a new target, so an automatic
    // exposure snaps to its first measurement again. Bloom (enabled with an intensity above 0; an intensity of 0 is
    // off) builds its images (about 1.3 half-size images, 4 bytes a texel where the device allows) the first frame it
    // is on and records its passes every frame; a view without it holds and records nothing for it, and turning it
    // off hands the images to the deferred destruction queue. A debug view (PostDebugView) shows an internal image in
    // place of the tonemapped scene; the velocity one makes the view record a velocity prepass (about 8 bytes a
    // pixel of images and one extra pass over the opaque geometry), which a view without it neither records nor holds.
    // Throws std::invalid_argument unless isValidPostProcessSettings.
    void setPostProcessSettings(const PostProcessSettings& settings);

    [[nodiscard]] const PostProcessSettings& getPostProcessSettings() const;

    // The sky the view shows where nothing is drawn, also in its ray traced reflections and through its glass, and whose
    // gradient its fog scatters. It does not light surfaces: set the lights to match. Takes effect from the next frame
    // and may change every frame; a disc or stars that are off cost nothing. Throws std::invalid_argument unless
    // isValidSkySettings.
    void setSkySettings(const SkySettings& settings);

    [[nodiscard]] const SkySettings& getSkySettings() const;

    // Tells the velocity buffer the camera jumped (a cut, a teleport), so the next frame shows no motion from the
    // pose before it instead of one frame of enormous motion. It also restarts the temporal anti-aliasing history
    // (the next resolve shows the current frame alone) and its jitter phase. A view that keeps no velocity or history
    // ignores it. Takes effect from the next frame; the first frame a view records velocity, and the first after a
    // resize, start fresh as well.
    void resetMotionHistory();

    // How the view's objects (the object pipeline) and volume surfaces are lit, from the next frame. deferred, the
    // default, draws them into a G-buffer, which the view then holds (20 bytes a pixel with the velocity and depth it
    // records too), and lights each pixel once in a full screen pass, so many lights and overdraw stay cheap. Their
    // opaque silhouettes get no multisampling; temporal anti-aliasing (TaaSettings) smooths them. forward lights them
    // as they are drawn: multisampled where RenderingManager::setMultisampling says, without that memory, and a little
    // faster in a simple scene. Everything else is
    // drawn forward, on top, in both. While ray tracing is on the view ignores this: a traced view records no lighting
    // pass and holds no G-buffer for it. Throws std::invalid_argument for an unknown value.
    void setShading(ViewShading shading);

    [[nodiscard]] ViewShading getShading() const;

    void setDraws2D(bool draws2D);

    [[nodiscard]] bool getDraws2D() const;

    // Without them the view draws no cascades: its rasterized directional lights and its fog, ray traced or not, are
    // unshadowed. Ray traced surfaces trace their shadows as ever. When no view wants them, their maps are freed. From
    // the next frame.
    void setDirectionalShadows(bool directionalShadows);

    [[nodiscard]] bool getDirectionalShadows() const;

    // The view draws the grid when this and the renderer's own setting (Renderer3D::enableGrid) are both on. From the
    // next frame.
    void setDrawsGrid(bool drawsGrid);

    [[nodiscard]] bool getDrawsGrid() const;

    // For an application presentation: whether its window is focused and the image was what was last pressed, with no
    // text input active. Otherwise whether the view is the focused window (or the main window view while no ImGui window
    // wants the mouse). As of the last frame's layout.
    [[nodiscard]] bool isFocused() const;

    // Whether the cursor is over the view (for an application presentation its image, or the image is held), rather
    // than covered by another window.
    [[nodiscard]] bool isHovered() const;

    // True while the right button is held after being pressed over the view. The drag keeps it even once the cursor leaves
    // the view.
    [[nodiscard]] bool isRightDragged() const;

    [[nodiscard]] ViewRect getRect() const;

    // How large the image is rendered, from the next frame. It is stretched with bilinear filtering to the shown size,
    // 2D shapes and text included, which keep their size and place. A new rendered size builds new images and retires
    // the old, so temporal history, motion and automatic exposure start over; a view that is not laid out gives its
    // images up at once. Throws std::invalid_argument unless isValidRenderResolution.
    void setRenderResolution(const RenderResolution& resolution);

    [[nodiscard]] const RenderResolution& getRenderResolution() const;

    // Pixels of the image shown this frame; 0 x 0 when the view is hidden: it has no area, or there is no memory for
    // its images, which is said on std::cerr and tried again until there is.
    [[nodiscard]] vk::Extent2D getExtent() const;

    // Framebuffer pixels the image is shown at this frame; 0 x 0 when the view is hidden.
    [[nodiscard]] vk::Extent2D getShownExtent() const;

    // Called once per frame right after the view's image is drawn; pass nullptr / an empty function to clear. The callback
    // can't create or destroy views (RenderingManager throws); record what to change and do it before the next render().
    void setOverlay(ViewOverlayCallback callback);

  protected:
    // Destroys the images at once, which needs an idle device. RenderingManager::destroyView retires them instead
    // (retireRenderTarget) and then shuts the view down, with frames in flight.
    void destroyVulkanObjects() override;

  private:
    friend class RenderingManager;

    // The view's images, sets and picking images, which the engine records into; the display image of each frame in
    // flight is getDisplayImageResource. Null once shut down.
    [[nodiscard]] const std::shared_ptr<RenderTarget>& getRenderTarget() const;

    // No image this frame, and no input
    void clearLayout();

    // Draws the button over the view's image that takes its mouse presses, and updates the view's hover, focus and drag
    void updateImageInput();

    // For an application presentation, after its button: hover and focus are the image's, not its window's
    void updatePlacedInput(bool imageHovered);

    [[nodiscard]] uint32_t getMaxImageDimension() const;

    // Starts the right-button drag on a press when pressStartsDrag, and ends it on release. Returns whether a drag
    // started this frame.
    bool updateRightDrag(bool pressStartsDrag);

    // Runs the overlay in drawImage, leaving the window's last item and layout as they were
    void runPlacedOverlay();

    // Gives the target's scene pass images the scene's sample count, as resizeRenderTarget gives it an extent: only
    // before the frame being recorded has used them. Returns false when there is no memory, which leaves the view a
    // target with no images for resizeRenderTarget to size again.
    [[nodiscard]] bool applySampleCount();

    // Hands the target to the device's deferred destruction queue
    void retireRenderTarget();

    // For a view not laid out this frame: retires images of a size its resolution no longer asks for, leaving a target
    // with none for resizeRenderTarget to size when the view is shown. Only before the frame being recorded has used
    // them.
    void releaseStaleImages();

    // Gives the target the extent, which is not zero, without idling the device (chooseViewTargetResize): a target with
    // no images is sized in place, one with images is replaced by a new target and retired. Only while a frame is
    // recorded, before it uses the view's images. Returns false when the target doesn't have the extent for want of
    // memory, so the view must not be rendered or shown: call it again each frame, and it tries again when m_sizingRetry
    // says so.
    [[nodiscard]] bool resizeRenderTarget(vk::Extent2D extent);

    // Throws when there is no memory, leaving a target with no images, or the old one when not even that can be made
    void sizeRenderTarget(ViewTargetResize resize,
                          vk::Extent2D extent);

    void replaceRenderTarget(vk::Extent2D extent);

    std::string m_name;

    ViewPresentation m_presentation;

    uint32_t m_slot;

    std::shared_ptr<Camera> m_camera;

    glm::vec3 m_cameraPosition{ 0.0f };
    glm::mat4 m_viewMatrix{ 1.0f };

    float m_fieldOfView;
    float m_nearPlane;
    float m_farPlane;

    bool m_draws2D;

    ViewRendering m_rendering = ViewRendering::everyFrame;
    FrameRequests m_requests;
    // The frames that render it
    SubmissionWatch m_submissions;
    uint64_t m_renderedFrameCount = 0;
    // RenderingManager's number of the last frame that rendered the view
    uint64_t m_lastRenderedFrame = 0;
    // Whether this frame renders the view, and the frame-in-flight slot whose image it shows
    bool m_renderNow = false;
    uint32_t m_shownSlot = 0;

    // The ImGui frame drawImage was last called in, and the framebuffer scale of the window it was in
    int m_placedFrame = -1;
    float m_placedScaleX = 1.0f;
    float m_placedScaleY = 1.0f;
    // While drawImage runs the overlay, which can't create or destroy views
    bool m_runningOverlay = false;

    bool m_directionalShadows = true;
    bool m_drawsGrid = true;

    ViewShading m_shading = ViewShading::deferred;

    PostProcessSettings m_postProcess;

    SkySettings m_sky;

    // Set by resetMotionHistory, taken by RenderingManager::collectRenderedViews
    bool m_motionHistoryReset = false;

    // What RenderingManager last reported for this view while ray tracing, so it prints only changes
    std::optional<RayTracedChoice> m_reportedRayTracedChoice;

    bool m_isFocused = false;
    bool m_isHovered = false;
    bool m_ownsRightDrag = false;
    // Whether an application placed image was what its window was last pressed on
    bool m_ownsFocus = false;

    RenderResolution m_resolution;

    vk::Extent2D m_extent{ 0, 0 };
    vk::Extent2D m_shownExtent{ 0, 0 };
    // The shown size the target's images were last made for, kept while the view is hidden
    vk::Extent2D m_sizedShownExtent{ 0, 0 };

    ViewRect m_rect;

    // Shown pixels per unit of the 2D pass's coordinate space, for the window the view is shown in.
    float m_pixelsPer2DUnit = 1.0f;

    ViewOverlayCallback m_overlay;

    // What a replacement target is built from
    vk::CommandPool m_commandPool;
    std::shared_ptr<const RenderTargetLayouts> m_layouts;

    std::shared_ptr<RenderTarget> m_renderTarget;

    // For the target's images. The first wait outlasts the frames in flight, so what they used has been freed by then.
    MemoryRetry m_sizingRetry { 4, 64 };
  };

} // namespace vke

#endif //VKE_VIEW_H
