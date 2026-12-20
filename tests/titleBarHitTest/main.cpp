// Headless checks of the custom decoration's hit test and click logic (TitleBar.h). No engine, no GPU: ctest runs
// this.
#include "source/components/window/TitleBar.h"
#include <array>
#include <cstdlib>
#include <iostream>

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

  // An 800x600 window with a 32 pixel caption, three 46 pixel buttons at its right end and a menu at its left.
  constexpr std::array<vke::TitleBarRect, 1> MENU {{ { 8.0f, 0.0f, 60.0f, 32.0f } }};

  vke::TitleBarLayout layout()
  {
    return {
      .caption = { 0.0f, 0.0f, 800.0f, 32.0f },
      .minimizeButton = { 662.0f, 0.0f, 46.0f, 32.0f },
      .maximizeButton = { 708.0f, 0.0f, 46.0f, 32.0f },
      .closeButton = { 754.0f, 0.0f, 46.0f, 32.0f },
      .interactive = MENU
    };
  }

  constexpr vke::WindowHitFrame FRAME { .width = 800.0f, .height = 600.0f, .resizeBorder = 8.0f };

  vke::WindowHit hit(const float x,
                     const float y,
                     const vke::WindowHitFrame& frame = FRAME)
  {
    return vke::hitTestWindow(layout(), x, y, frame);
  }

  void checkRegions()
  {
    using vke::WindowHit;

    check(hit(400.0f, 16.0f) == WindowHit::caption, "the caption between menu and buttons drags");
    check(hit(30.0f, 16.0f) == WindowHit::client, "an interactive rectangle in the caption stays client");
    check(hit(680.0f, 16.0f) == WindowHit::minimizeButton, "the minimize button");
    check(hit(730.0f, 16.0f) == WindowHit::maximizeButton, "the maximize button");
    check(hit(770.0f, 16.0f) == WindowHit::closeButton, "the close button");
    check(hit(400.0f, 300.0f) == WindowHit::client, "below the caption is client");

    // Half-open rectangles: a shared edge belongs to the button on its right.
    check(hit(708.0f, 16.0f) == WindowHit::maximizeButton, "a shared edge goes to the right-hand button");
    check(hit(400.0f, 32.0f) == WindowHit::client, "the caption's bottom edge is client");

    const std::array<vke::TitleBarRect, 1> overButton {{ { 700.0f, 0.0f, 100.0f, 32.0f } }};
    vke::TitleBarLayout covered = layout();
    covered.interactive = overButton;
    check(vke::hitTestWindow(covered, 730.0f, 16.0f, FRAME) == WindowHit::maximizeButton,
          "a button wins over an interactive rectangle on it");

    vke::TitleBarLayout stacked = layout();
    stacked.minimizeButton = stacked.closeButton;
    check(vke::hitTestWindow(stacked, 770.0f, 16.0f, FRAME) == WindowHit::closeButton, "close wins over minimize");

    check(hit(-1.0f, 16.0f) == WindowHit::client, "a point left of the window is client");
    check(hit(800.0f, 16.0f) == WindowHit::client, "a point at the right edge is outside");
  }

  void checkResizeEdges()
  {
    using vke::WindowHit;

    check(hit(2.0f, 300.0f) == WindowHit::resizeLeft, "left edge");
    check(hit(797.0f, 300.0f) == WindowHit::resizeRight, "right edge");
    check(hit(792.0f, 300.0f) == WindowHit::resizeRight, "the right border starts at width - border");
    check(hit(791.0f, 300.0f) == WindowHit::client, "and not before");
    check(hit(400.0f, 592.0f) == WindowHit::resizeBottom, "the bottom border starts at height - border");
    check(hit(400.0f, 2.0f) == WindowHit::resizeTop, "top edge over the caption resizes");
    check(hit(400.0f, 597.0f) == WindowHit::resizeBottom, "bottom edge");
    check(hit(2.0f, 2.0f) == WindowHit::resizeTopLeft, "top left corner");
    check(hit(797.0f, 2.0f) == WindowHit::resizeTopRight, "top right corner wins over the close button");
    check(hit(2.0f, 597.0f) == WindowHit::resizeBottomLeft, "bottom left corner");
    check(hit(797.0f, 597.0f) == WindowHit::resizeBottomRight, "bottom right corner");
    check(hit(770.0f, 8.0f) == WindowHit::closeButton, "just inside the border is the button again");

    vke::WindowHitFrame maximized = FRAME;
    maximized.resizable = false;
    check(hit(797.0f, 2.0f, maximized) == WindowHit::closeButton, "a maximized window has no resize edges");
    check(hit(400.0f, 2.0f, maximized) == WindowHit::caption, "a maximized window drags from its top row");

    vke::WindowHitFrame nativeBorder = FRAME;
    nativeBorder.resizeBorder = 0.0f;
    check(hit(2.0f, 300.0f, nativeBorder) == WindowHit::client, "no border leaves the edges to the window system");

    vke::WindowHitFrame fullscreen = FRAME;
    fullscreen.fullscreen = true;
    check(hit(400.0f, 16.0f, fullscreen) == WindowHit::client, "a fullscreen window has no caption");
    check(hit(770.0f, 16.0f, fullscreen) == WindowHit::client, "or buttons");
  }

  void checkEmptyLayout()
  {
    const vke::TitleBarLayout empty;
    check(vke::hitTestWindow(empty, 400.0f, 16.0f, FRAME) == vke::WindowHit::client, "no layout yet is all client");
    check(vke::hitTestWindow(empty, 2.0f, 300.0f, FRAME) == vke::WindowHit::resizeLeft, "but keeps resize edges");
    check(vke::TitleBarRect{ 0.0f, 0.0f, 0.0f, 10.0f }.isEmpty(), "a zero-width rectangle is empty");
    check(!vke::TitleBarRect{ 0.0f, 0.0f, 0.0f, 10.0f }.contains(0.0f, 5.0f), "and contains nothing");
  }

  void checkButtonClicks()
  {
    using vke::TitleBarControl;
    using vke::WindowHit;

    vke::TitleBarButtonTracker tracker;

    tracker.press(WindowHit::closeButton);
    check(tracker.pressed() == TitleBarControl::close, "a press on a button holds it");
    check(tracker.release(WindowHit::closeButton) == TitleBarControl::close, "release on it clicks");
    check(!tracker.pressed(), "and clears it");

    tracker.press(WindowHit::maximizeButton);
    check(!tracker.release(WindowHit::minimizeButton), "release on another button does not click");
    check(!tracker.pressed(), "and still clears the press");

    tracker.press(WindowHit::minimizeButton);
    check(!tracker.release(WindowHit::caption), "release off the buttons cancels");

    tracker.press(WindowHit::caption);
    check(!tracker.pressed(), "a press on the caption holds no button");
    check(!tracker.release(WindowHit::closeButton), "so a release on a button clicks nothing");

    tracker.press(WindowHit::closeButton);
    tracker.cancel();
    check(!tracker.release(WindowHit::closeButton), "a cancelled press clicks nothing");
  }

  void checkDoubleClicks()
  {
    vke::DoubleClickDetector detector(0.4, 4.0f);

    check(!detector.press(1.0, 100.0f, 10.0f), "a first press is single");
    check(detector.press(1.3, 102.0f, 11.0f), "a second one close in time and place is double");
    check(!detector.press(1.5, 102.0f, 11.0f), "a third press starts over");
    check(!detector.press(2.0, 102.0f, 11.0f), "too late is single again");
    check(!detector.press(2.1, 120.0f, 11.0f), "too far is single");
    check(detector.press(2.5, 120.0f, 11.0f), "the interval's end still counts");
    check(!detector.press(2.6, 120.0f, 11.0f), "after a double, a press starts over");
    check(detector.press(2.7, 121.0f, 12.0f), "and a near one is double");

    check(!detector.press(3.0, 0.0f, 0.0f), "press");
    detector.reset();
    check(!detector.press(3.1, 0.0f, 0.0f), "a reset forgets the first press");
  }

  void checkMoveResizeDirections()
  {
    using vke::WindowHit;

    check(vke::netWmMoveResizeDirection(WindowHit::resizeTopLeft) == 0, "_NET_WM_MOVERESIZE_SIZE_TOPLEFT");
    check(vke::netWmMoveResizeDirection(WindowHit::resizeTop) == 1, "_SIZE_TOP");
    check(vke::netWmMoveResizeDirection(WindowHit::resizeTopRight) == 2, "_SIZE_TOPRIGHT");
    check(vke::netWmMoveResizeDirection(WindowHit::resizeRight) == 3, "_SIZE_RIGHT");
    check(vke::netWmMoveResizeDirection(WindowHit::resizeBottomRight) == 4, "_SIZE_BOTTOMRIGHT");
    check(vke::netWmMoveResizeDirection(WindowHit::resizeBottom) == 5, "_SIZE_BOTTOM");
    check(vke::netWmMoveResizeDirection(WindowHit::resizeBottomLeft) == 6, "_SIZE_BOTTOMLEFT");
    check(vke::netWmMoveResizeDirection(WindowHit::resizeLeft) == 7, "_SIZE_LEFT");
    check(vke::netWmMoveResizeDirection(WindowHit::caption) == 8, "_MOVE");
    check(!vke::netWmMoveResizeDirection(WindowHit::closeButton), "a button moves nothing");
    check(!vke::netWmMoveResizeDirection(WindowHit::client), "client moves nothing");

    check(vke::isResizeHit(WindowHit::resizeLeft) && !vke::isResizeHit(WindowHit::closeButton), "isResizeHit");
  }

} // namespace

int main()
{
  checkRegions();
  checkResizeEdges();
  checkEmptyLayout();
  checkButtonClicks();
  checkDoubleClicks();
  checkMoveResizeDirections();

  std::cout << g_checks - g_failures << '/' << g_checks << " title bar checks passed\n";
  return g_failures == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
