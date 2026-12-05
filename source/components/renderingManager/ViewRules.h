#ifndef VKE_VIEWRULES_H
#define VKE_VIEWRULES_H

#include <cstddef>
#include <optional>
#include <span>
#include <string_view>

// The rules of views that need no Vulkan, so a headless check can run them (tests/viewRules).

namespace vke {

  enum class ViewPresentation {
    imGuiWindow, // an ImGui window titled by the view's name: dockable (ImGuiInstance::dockCenter(name)) and detachable
    mainWindow   // fills the main window, drawn to the swapchain before ImGui; at most one such view
  };

  // What a new view's name and presentation are checked against
  struct LiveViewInfo {
    std::string_view name;
    ViewPresentation presentation = ViewPresentation::imGuiWindow;
  };

  enum class ViewValidation {
    valid,
    emptyName,
    duplicateName,
    secondMainWindow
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

  // What the frame's draw lists hold, whose total is the draw slot capacity
  struct DrawSlotCounts {
    // Lists the point and spot light shadow maps draw, shared by every view: one per point light cube face and spot light
    // that casts
    size_t shadowLists = 0;
    // Lists one view draws the directional light shadow maps from: one per configured cascade of each directional light
    // that casts. Every view builds its own, since its cascades are fitted to its camera.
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
