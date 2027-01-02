#ifndef VKE_VIEWRULES_H
#define VKE_VIEWRULES_H

#include "ViewMask.h"
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>

// The rules of views that need no Vulkan, so a headless check can run them (tests/viewRules).

namespace vke {

  enum class ViewPresentation {
    imGuiWindow, // an ImGui window titled by the view's name: dockable (ImGuiInstance::dockCenter(name)) and detachable
    mainWindow,  // fills the main window, drawn to the swapchain before ImGui; at most one such view
    application  // where the application places it in a window of its own (View::drawImage)
  };

  // When a shown view renders
  enum class ViewRendering : uint32_t {
    everyFrame,
    onRequest // only for requested frames (View::requestRender), or when it has no image of its size; else it keeps it
  };

  [[nodiscard]] constexpr bool isValidViewRendering(const ViewRendering rendering)
  {
    return rendering == ViewRendering::everyFrame || rendering == ViewRendering::onRequest;
  }

  [[nodiscard]] constexpr bool viewNeedsRender(const ViewRendering rendering,
                                               const uint32_t requestedFrames,
                                               const bool hasImage,
                                               const bool picks)
  {
    return rendering == ViewRendering::everyFrame || requestedFrames > 0 || !hasImage || picks;
  }

  // The frames an on request view is still to render. One taken by a frame that was never submitted comes back.
  class FrameRequests {
  public:
    // At least this many from now on
    constexpr void request(const uint32_t frames)
    {
      m_waiting = std::max(m_waiting, frames);
      m_waitingIfLost = std::max(m_waitingIfLost, frames);
    }

    [[nodiscard]] constexpr uint32_t waiting() const
    {
      return m_waiting;
    }

    // The frame being built answers one, if any waits
    constexpr void take()
    {
      m_waiting -= m_waiting > 0 ? 1 : 0;
    }

    // Once the frame that took them is submitted
    constexpr void submitted()
    {
      m_waitingIfLost = m_waiting;
    }

    // At the start of a frame
    constexpr void restoreLost()
    {
      m_waiting = m_waitingIfLost;
    }

  private:
    uint32_t m_waiting = 0;
    // What is waiting again when the frame being built is never submitted
    uint32_t m_waitingIfLost = 0;
  };

  // Whether a one-shot pick waits on this view: only a rendered view's picking image can answer it
  [[nodiscard]] constexpr bool viewTakesPick(const bool hovered,
                                             const bool pickRequested)
  {
    return hovered && pickRequested;
  }

  // Whether an on request view that renders in this frame skipped the one before, so its temporal state is stale
  [[nodiscard]] constexpr bool viewRenderedAfterGap(const ViewRendering rendering,
                                                    const uint64_t lastRenderedFrame,
                                                    const uint64_t frame)
  {
    return rendering == ViewRendering::onRequest && lastRenderedFrame + 1 != frame;
  }

  // The ImTextureID an application placed view's image is submitted to ImGui with, until the engine puts the view's
  // descriptor set in its place. At the top of the address range, where no descriptor set handle is.
  inline constexpr uint64_t s_viewImagePlaceholderBase = 0xFFFF'FFFF'FFFF'FF00ull;

  [[nodiscard]] constexpr uint64_t viewImagePlaceholder(const uint32_t slot)
  {
    return s_viewImagePlaceholderBase + slot;
  }

  [[nodiscard]] constexpr std::optional<uint32_t> viewImagePlaceholderSlot(const uint64_t textureId)
  {
    if (textureId < s_viewImagePlaceholderBase || textureId - s_viewImagePlaceholderBase >= ViewMask::s_maxViews)
    {
      return std::nullopt;
    }

    return static_cast<uint32_t>(textureId - s_viewImagePlaceholderBase);
  }

  // How a view's objects and volume surfaces are lit. Everything else is drawn forward in both.
  enum class ViewShading : uint32_t {
    forward, // each is lit as it is drawn
    deferred // they are drawn into the G-buffer and each pixel is lit once, in a full screen pass
  };

  [[nodiscard]] constexpr bool isValidViewShading(const ViewShading shading)
  {
    return shading == ViewShading::forward || shading == ViewShading::deferred;
  }

  // What a view is rendered with: its choice, but forward while ray tracing, which has no lighting pass
  [[nodiscard]] constexpr ViewShading effectiveShading(const ViewShading shading,
                                                       const bool rayTraced)
  {
    return rayTraced ? ViewShading::forward : shading;
  }

  // What a new view's name and presentation are checked against
  struct LiveViewInfo {
    std::string_view name;
    ViewPresentation presentation = ViewPresentation::imGuiWindow;
  };

  enum class ViewValidation {
    valid,
    emptyName,
    duplicateName,
    secondMainWindow,
    tooManyViews
  };

  [[nodiscard]] constexpr ViewValidation validateNewView(const std::string_view name,
                                                         const ViewPresentation presentation,
                                                         const std::span<const LiveViewInfo> live)
  {
    if (name.empty())
    {
      return ViewValidation::emptyName;
    }

    for (const LiveViewInfo& view : live)
    {
      if (view.name == name)
      {
        return ViewValidation::duplicateName;
      }
    }

    if (presentation == ViewPresentation::mainWindow)
    {
      for (const LiveViewInfo& view : live)
      {
        if (view.presentation == ViewPresentation::mainWindow)
        {
          return ViewValidation::secondMainWindow;
        }
      }
    }

    if (live.size() >= ViewMask::s_maxViews)
    {
      return ViewValidation::tooManyViews;
    }

    return ViewValidation::valid;
  }

  // The std::invalid_argument text for a rejected view
  [[nodiscard]] constexpr const char* describeViewValidation(const ViewValidation validation)
  {
    switch (validation)
    {
      case ViewValidation::emptyName:
        return "a view needs a name";
      case ViewValidation::duplicateName:
        return "a live view already has this name";
      case ViewValidation::secondMainWindow:
        return "only one view can fill the main window";
      case ViewValidation::tooManyViews:
        return "at most 32 views can be live at once";
      case ViewValidation::valid:
        break;
    }

    return "";
  }

  // What the frame knows of a view, in creation order
  struct ViewFrameFlags {
    // Has area this frame, so it is drawn
    bool rendered = false;
    bool hovered = false;
  };

  // The view whose picking image the frame draws and reads back: the first rendered view the cursor is over, else the
  // first rendered view; none when no view is rendered.
  [[nodiscard]] constexpr std::optional<size_t> choosePickingView(const std::span<const ViewFrameFlags> views)
  {
    std::optional<size_t> firstRendered;

    for (size_t i = 0; i < views.size(); ++i)
    {
      if (!views[i].rendered)
      {
        continue;
      }

      if (views[i].hovered)
      {
        return i;
      }

      if (!firstRendered)
      {
        firstRendered = i;
      }
    }

    return firstRendered;
  }

  enum class ViewTargetResize {
    none,        // the target already has the size
    sizeInPlace, // the target has no images yet, so no command buffer has bound its sets
    replace      // the target has images the frames in flight may use: build a new target and retire this one
  };

  // How a view's render target gets a new size. A zero new extent is no size at all (the view is not rendered and
  // keeps its images), so it changes nothing.
  [[nodiscard]] constexpr ViewTargetResize chooseViewTargetResize(const uint32_t currentWidth,
                                                                  const uint32_t currentHeight,
                                                                  const uint32_t newWidth,
                                                                  const uint32_t newHeight)
  {
    if (newWidth == 0 || newHeight == 0 || (currentWidth == newWidth && currentHeight == newHeight))
    {
      return ViewTargetResize::none;
    }

    if (currentWidth == 0 || currentHeight == 0)
    {
      return ViewTargetResize::sizeInPlace;
    }

    return ViewTargetResize::replace;
  }

  // A view's width and height in 2D units. Kept as fractions: whole units would stretch 2D content, and a view smaller
  // than one unit would have a size of 0, which the 2D shaders divide by.
  [[nodiscard]] constexpr std::array<float, 2> viewSize2D(const uint32_t width,
                                                          const uint32_t height,
                                                          const float pixelsPerUnit)
  {
    return { static_cast<float>(width) / pixelsPerUnit, static_cast<float>(height) / pixelsPerUnit };
  }

  // What the frame's draw lists hold, whose total is the draw slot capacity
  struct DrawSlotCounts {
    // Lists the point and spot light shadow maps draw, shared by every view: one per point light cube face and spot light
    // with a map
    size_t shadowLists = 0;
    // Lists one view draws the directional light shadow maps from: one per configured cascade of each directional light
    // with a map. Every view builds its own, since its cascades are fitted to its camera.
    size_t directionalShadowLists = 0;
    // Render submissions
    size_t submissions = 0;
    // Pickable render submissions
    size_t pickable = 0;
    // Outline submissions
    size_t outlines = 0;
    // Chunks of the submitted volume surfaces, and of the volume surfaces' outlines
    size_t volumeSubmissionChunks = 0;
    size_t volumeOutlineChunks = 0;
  };

  // The most draw slots a frame's lists can hold. Each shadow list and each view's pipeline lists take at most every
  // submission (together, a view's pipeline lists exactly that many), then the pickable ones once and each view's
  // outlines. The point and spot shadow lists are built once and the directional ones once per view. The volume surfaces
  // add the same lists of their chunks: the shadow lists, picking once, and each view's main pass, then each view's
  // outlines.
  [[nodiscard]] constexpr size_t drawSlotCapacity(const DrawSlotCounts& counts,
                                                  const size_t viewCount)
  {
    const size_t shared = counts.shadowLists * (counts.submissions + counts.volumeSubmissionChunks) +
                          counts.pickable + counts.volumeSubmissionChunks;

    const size_t perView = (counts.directionalShadowLists + 1) * (counts.submissions + counts.volumeSubmissionChunks) +
                           counts.outlines + counts.volumeOutlineChunks;

    return shared + viewCount * perView;
  }

} // namespace vke

#endif //VKE_VIEWRULES_H
