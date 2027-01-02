// Headless checks of the view rules: which new views are accepted, which view the frame picks in, how a target is
// resized and how many draw slots a frame needs. No engine, no GPU: ctest runs this.
#include "source/components/renderingManager/ViewRules.h"
#include <array>
#include <cstddef>
#include <iostream>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

namespace {

  int g_checks = 0;
  int g_failures = 0;

  void check(const bool condition,
             const char* name)
  {
    ++g_checks;

    if (!condition)
    {
      ++g_failures;
      std::cout << "FAIL: " << name << '\n';
    }
  }

  using vke::ViewPresentation;
  using vke::ViewValidation;

  void checkValidation()
  {
    const std::array<vke::LiveViewInfo, 2> live {{
      { "Scene View", ViewPresentation::imGuiWindow },
      { "Game", ViewPresentation::mainWindow }
    }};

    const std::span<const vke::LiveViewInfo> none;

    check(vke::validateNewView("", ViewPresentation::imGuiWindow, none) == ViewValidation::emptyName,
          "an empty name is rejected");
    check(vke::validateNewView("", ViewPresentation::imGuiWindow, live) == ViewValidation::emptyName,
          "an empty name is rejected before anything else is looked at");
    check(vke::validateNewView("Scene View", ViewPresentation::imGuiWindow, live) == ViewValidation::duplicateName,
          "a name a live view has is rejected");
    check(vke::validateNewView("Game", ViewPresentation::imGuiWindow, live) == ViewValidation::duplicateName,
          "the name of the main window view is taken too");
    check(vke::validateNewView("scene view", ViewPresentation::imGuiWindow, live) == ViewValidation::valid,
          "names compare exactly, case included");
    check(vke::validateNewView("Other", ViewPresentation::mainWindow, live) == ViewValidation::secondMainWindow,
          "a second main window view is rejected");
    check(vke::validateNewView("Other", ViewPresentation::mainWindow, none) == ViewValidation::valid,
          "the first main window view is accepted");
    check(vke::validateNewView("Other", ViewPresentation::mainWindow, std::span(live).first(1)) == ViewValidation::valid,
          "a main window view is accepted next to window views");
    check(vke::validateNewView("Other", ViewPresentation::imGuiWindow, live) == ViewValidation::valid,
          "any number of window views are accepted");
    check(vke::validateNewView("Scene View", ViewPresentation::mainWindow, live) == ViewValidation::duplicateName,
          "a duplicate name is reported ahead of a second main window");

    check(std::string_view(vke::describeViewValidation(ViewValidation::emptyName)) != "",
          "a rejection has a message");
    check(std::string_view(vke::describeViewValidation(ViewValidation::valid)).empty(), "an accepted view has none");
  }

  void checkFrameRequests()
  {
    vke::FrameRequests requests;

    requests.take();
    requests.restoreLost();
    check(requests.waiting() == 0, "taking from no requests takes none");

    requests.request(2);
    requests.request(1);
    check(requests.waiting() == 2, "a smaller request does not shorten a larger one");

    requests.take();
    check(requests.waiting() == 1, "a frame takes one");

    requests.submitted();
    requests.restoreLost();
    check(requests.waiting() == 1, "a submitted frame's stays taken");

    requests.take();
    requests.restoreLost();
    check(requests.waiting() == 1, "a lost frame's comes back");

    requests.restoreLost();
    check(requests.waiting() == 1, "and only once");

    requests.take();
    requests.request(1);
    requests.submitted();
    check(requests.waiting() == 1, "one made while the frame is built is for the next");

    requests.take();
    requests.request(1);
    requests.restoreLost();
    check(requests.waiting() == 1, "one made again after a loss does not add to the one that came back");
  }

  void checkViewLimit()
  {
    std::vector<vke::LiveViewInfo> live(vke::ViewMask::s_maxViews - 1, { "x", ViewPresentation::imGuiWindow });

    check(vke::validateNewView("y", ViewPresentation::imGuiWindow, live) == ViewValidation::valid,
          "the 32nd live view is accepted");

    live.push_back({ "z", ViewPresentation::imGuiWindow });

    check(vke::validateNewView("y", ViewPresentation::imGuiWindow, live) == ViewValidation::tooManyViews,
          "a 33rd live view is rejected");
    check(vke::validateNewView("z", ViewPresentation::imGuiWindow, live) == ViewValidation::duplicateName,
          "a duplicate name is reported ahead of the limit");
    check(vke::validateNewView("", ViewPresentation::imGuiWindow, live) == ViewValidation::emptyName,
          "an empty name is reported ahead of the limit");
    check(std::string_view(vke::describeViewValidation(ViewValidation::tooManyViews)) != "",
          "the limit has a message");
  }

  void checkPickingView()
  {
    using Flags = vke::ViewFrameFlags;

    check(!vke::choosePickingView({}).has_value(), "no views: no picking view");

    const std::array<Flags, 2> notRendered {{ { false, false }, { false, true } }};
    check(!vke::choosePickingView(notRendered).has_value(), "no view rendered: none, even if one is hovered");

    const std::array<Flags, 3> noneHovered {{ { false, false }, { true, false }, { true, false } }};
    check(vke::choosePickingView(noneHovered) == std::optional<size_t>{ 1 }, "none hovered: the first rendered view");

    const std::array<Flags, 3> secondHovered {{ { true, false }, { true, true }, { true, false } }};
    check(vke::choosePickingView(secondHovered) == std::optional<size_t>{ 1 },
          "a hovered view wins over an earlier one");

    const std::array<Flags, 3> twoHovered {{ { true, false }, { true, true }, { true, true } }};
    check(vke::choosePickingView(twoHovered) == std::optional<size_t>{ 1 }, "of several hovered views, the first");

    const std::array<Flags, 2> hoveredNotRendered {{ { true, false }, { false, true } }};
    check(vke::choosePickingView(hoveredNotRendered) == std::optional<size_t>{ 0 },
          "a hovered view that is not rendered is not chosen");
  }

  void checkTargetResize()
  {
    using vke::ViewTargetResize;

    check(vke::chooseViewTargetResize(640, 480, 640, 480) == ViewTargetResize::none, "the same size changes nothing");
    check(vke::chooseViewTargetResize(0, 0, 640, 480) == ViewTargetResize::sizeInPlace,
          "a target never sized is sized in place");
    check(vke::chooseViewTargetResize(0, 480, 640, 480) == ViewTargetResize::sizeInPlace,
          "a target with no width is sized in place");
    check(vke::chooseViewTargetResize(640, 0, 640, 480) == ViewTargetResize::sizeInPlace,
          "a target with no height is sized in place");
    check(vke::chooseViewTargetResize(640, 480, 800, 480) == ViewTargetResize::replace,
          "a new width replaces the target");
    check(vke::chooseViewTargetResize(640, 480, 640, 600) == ViewTargetResize::replace,
          "a new height replaces the target");
    check(vke::chooseViewTargetResize(640, 480, 800, 600) == ViewTargetResize::replace,
          "a new width and height replace the target");
    check(vke::chooseViewTargetResize(640, 480, 0, 0) == ViewTargetResize::none, "no area keeps the images");
    check(vke::chooseViewTargetResize(640, 480, 0, 480) == ViewTargetResize::none, "no width keeps the images");
    check(vke::chooseViewTargetResize(640, 480, 640, 0) == ViewTargetResize::none, "no height keeps the images");
    check(vke::chooseViewTargetResize(0, 0, 0, 0) == ViewTargetResize::none, "nothing to size changes nothing");

    static_assert(vke::chooseViewTargetResize(0, 0, 1, 1) == ViewTargetResize::sizeInPlace);
    static_assert(vke::chooseViewTargetResize(1, 1, 2, 1) == ViewTargetResize::replace);
  }

  void checkDrawSlotCapacity()
  {
    // One view is the old single-view formula: (lists + 1) * submissions + pickable + outlines +
    // (lists + 2) * surface chunks + outline chunks
    const vke::DrawSlotCounts counts {
      .shadowLists = 3,
      .submissions = 10,
      .pickable = 4,
      .outlines = 2,
      .volumeSubmissionChunks = 5,
      .volumeOutlineChunks = 1
    };

    check(vke::drawSlotCapacity(counts, 1) == (3 + 1) * 10 + 4 + 2 + (3 + 2) * 5 + 1, "one view needs the single-view total");

    // Each further view adds its own pipeline, volume and outline lists, and nothing else
    const size_t perView = 10 + 5 + 2 + 1;

    check(vke::drawSlotCapacity(counts, 2) - vke::drawSlotCapacity(counts, 1) == perView, "a view adds its own lists");
    check(vke::drawSlotCapacity(counts, 4) - vke::drawSlotCapacity(counts, 3) == perView, "every view adds the same");

    // The shadow and picking lists are written once however many views there are
    const vke::DrawSlotCounts shared {
      .shadowLists = 6,
      .submissions = 7,
      .pickable = 7,
      .volumeSubmissionChunks = 2
    };

    const size_t sharedPart = 6 * (7 + 2) + 7 + 2;
    check(vke::drawSlotCapacity(shared, 0) == sharedPart, "with no view only the shared lists remain");
    check(vke::drawSlotCapacity(shared, 3) == sharedPart + 3 * (7 + 2), "shadow and picking lists are not repeated per view");

    // Each view builds its own directional cascade lists; the point and spot lists are still counted once
    const vke::DrawSlotCounts cascaded {
      .shadowLists = 3,
      .directionalShadowLists = 4,
      .submissions = 10,
      .pickable = 4,
      .outlines = 2,
      .volumeSubmissionChunks = 5,
      .volumeOutlineChunks = 1
    };

    const size_t cascadesPerView = 4 * (10 + 5);

    check(vke::drawSlotCapacity(cascaded, 1) == vke::drawSlotCapacity(counts, 1) + cascadesPerView,
          "one view adds its directional lists to the single-view total");
    check(vke::drawSlotCapacity(cascaded, 3) == vke::drawSlotCapacity(counts, 3) + 3 * cascadesPerView,
          "every view adds its directional lists");
    check(vke::drawSlotCapacity(cascaded, 3) - vke::drawSlotCapacity(cascaded, 2) == perView + cascadesPerView,
          "a view adds its directional lists to its own");
    check(vke::drawSlotCapacity(cascaded, 0) == 3 * (10 + 5) + 4 + 5, "with no view the directional lists are not counted");

    const vke::DrawSlotCounts pointAndSpotOnly {
      .shadowLists = 6,
      .submissions = 7,
      .volumeSubmissionChunks = 2
    };

    check(vke::drawSlotCapacity(pointAndSpotOnly, 4) == 6 * (7 + 2) + 2 + 4 * (7 + 2),
          "point and spot shadow lists are not repeated per view");

    check(vke::drawSlotCapacity({}, 5) == 0, "an empty frame needs none");
  }

  void checkSize2D()
  {
    check(vke::viewSize2D(800, 600, 1.0f) == std::array { 800.0f, 600.0f }, "at one pixel per unit the size is the extent");
    check(vke::viewSize2D(801, 3, 2.0f) == std::array { 400.5f, 1.5f }, "a size that is not whole keeps its fraction");
    check(vke::viewSize2D(1, 1, 2.0f) == std::array { 0.5f, 0.5f }, "a view smaller than one unit has a size above 0");
  }

  void checkOnRequest()
  {
    using vke::ViewRendering;

    check(vke::viewNeedsRender(ViewRendering::everyFrame, 0, true, false), "every frame renders with nothing requested");
    check(!vke::viewNeedsRender(ViewRendering::onRequest, 0, true, false), "on request keeps its image");
    check(vke::viewNeedsRender(ViewRendering::onRequest, 1, true, false), "a requested frame renders");
    check(vke::viewNeedsRender(ViewRendering::onRequest, 0, false, false), "a view without an image renders");
    check(vke::viewNeedsRender(ViewRendering::onRequest, 0, true, true), "a view a pick waits on renders");

    check(vke::viewTakesPick(true, true), "the hovered view takes a requested pick");
    check(!vke::viewTakesPick(false, true), "a view the cursor is not over takes no pick");
    check(!vke::viewTakesPick(true, false), "hovering alone renders nothing");

    check(!vke::viewRenderedAfterGap(ViewRendering::onRequest, 6, 7), "the frame after a rendered one follows it");
    check(vke::viewRenderedAfterGap(ViewRendering::onRequest, 5, 7), "a skipped frame is a gap");
    check(!vke::viewRenderedAfterGap(ViewRendering::everyFrame, 5, 7), "rendering every frame keeps its history");

    check(vke::isValidViewRendering(ViewRendering::onRequest), "on request is valid");
    check(!vke::isValidViewRendering(static_cast<ViewRendering>(2)), "only the named ways of rendering are valid");
  }

  void checkImagePlaceholders()
  {
    check(vke::viewImagePlaceholderSlot(vke::viewImagePlaceholder(0)) == 0u, "the first slot's placeholder names it");
    check(vke::viewImagePlaceholderSlot(vke::viewImagePlaceholder(31)) == 31u, "the last slot's placeholder names it");
    check(!vke::viewImagePlaceholderSlot(vke::viewImagePlaceholder(0) - 1), "the id below them is no placeholder");
    check(!vke::viewImagePlaceholderSlot(vke::viewImagePlaceholder(31) + 1), "the id above them is no placeholder");
    check(!vke::viewImagePlaceholderSlot(0), "no texture is no placeholder");
  }

} // namespace

int main()
{
  checkValidation();
  checkViewLimit();
  checkPickingView();
  checkTargetResize();
  checkDrawSlotCapacity();
  checkSize2D();
  checkOnRequest();
  checkFrameRequests();
  checkImagePlaceholders();

  std::cout << g_checks << " checks, " << g_failures << " failures\n";

  return g_failures == 0 ? 0 : 1;
}
