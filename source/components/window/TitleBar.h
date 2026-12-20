#ifndef VKE_TITLEBAR_H
#define VKE_TITLEBAR_H

#include <cstdint>
#include <optional>
#include <span>

// The platform-neutral side of an application-drawn title bar: what the application reports about its title bar and
// what it can query back. Engine-independent (no GLFW, no Vulkan), so the hit test runs in a headless check.
namespace vke {

  // standard: the window system draws the title bar and frame. custom: the application draws its own title bar,
  // and the window keeps native moving, resizing, snapping and window buttons through it.
  enum class WindowDecoration : uint8_t {
    standard,
    custom
  };

  // A rectangle in window content coordinates: the space of Window::getCursorPos, with the origin at the top left of
  // the client area. These are pixels on Windows and X11 and points on macOS, the same units as the ImGui main
  // viewport, less its position.
  struct TitleBarRect {
    float x = 0.0f;
    float y = 0.0f;
    float width = 0.0f;
    float height = 0.0f;

    [[nodiscard]] bool isEmpty() const;

    // Half-open: the right and bottom edges belong to the next rectangle.
    [[nodiscard]] bool contains(float px,
                                float py) const;
  };

  // The window buttons an application can draw in its title bar.
  enum class TitleBarControl : uint8_t {
    minimize,
    maximize,
    close
  };

  // Where the application draws its title bar, set again whenever it moves (every frame is fine). An empty rectangle
  // is absent. The buttons and the interactive rectangles take precedence over the caption they sit in.
  struct TitleBarLayout {
    // The draggable bar. Dragging it moves the window, double-clicking it maximizes or restores (on macOS it does what
    // the user's Dock setting says), and on Windows right-clicking it opens the system menu.
    TitleBarRect caption;

    // The window buttons. The engine handles their clicks natively, so the application draws them from
    // Window::getTitleBarControlState and does not treat them as its own buttons. On Windows 11, hovering the
    // maximize button opens the Snap Layouts flyout.
    TitleBarRect minimizeButton;
    TitleBarRect maximizeButton;
    TitleBarRect closeButton;

    // Parts of the caption that stay the application's own (a menu, tabs, a search box): clicks there reach the
    // application instead of moving the window. Copied by Window::setTitleBarLayout, so it only has to live for the
    // call.
    std::span<const TitleBarRect> interactive;
  };

  // What a point of the window is for, as the window system sees it.
  enum class WindowHit : uint8_t {
    client,
    caption,
    minimizeButton,
    maximizeButton,
    closeButton,
    resizeLeft,
    resizeRight,
    resizeTop,
    resizeBottom,
    resizeTopLeft,
    resizeTopRight,
    resizeBottomLeft,
    resizeBottomRight
  };

  // The window state the hit test depends on, read from the window when it runs.
  struct WindowHitFrame {
    float width = 0.0f;
    float height = 0.0f;
    // How far in from the window's edges a press resizes it; 0 leaves the edges to the window system.
    float resizeBorder = 0.0f;
    // False for a window that is maximized, fullscreen or not resizable, which has no resize edges.
    bool resizable = true;
    // A fullscreen window has no title bar: everything is client.
    bool fullscreen = false;
  };

  // Classifies a point: resize edges first (corners take a whole border-sized square), then the buttons, then the
  // interactive rectangles, then the caption, then client. A point outside the window is client.
  [[nodiscard]] WindowHit hitTestWindow(const TitleBarLayout& layout,
                                        float x,
                                        float y,
                                        const WindowHitFrame& frame);

  [[nodiscard]] bool isResizeHit(WindowHit hit);

  [[nodiscard]] std::optional<TitleBarControl> controlForHit(WindowHit hit);

  // The _NET_WM_MOVERESIZE direction (EWMH) for a caption or resize hit, or nothing for a hit that moves nothing.
  [[nodiscard]] std::optional<int> netWmMoveResizeDirection(WindowHit hit);

  // A title bar button the application draws, as the user is interacting with it.
  struct TitleBarControlState {
    bool hovered = false;
    // Pressed on this button and not yet released. Stays set while the pointer moves off, as a native button does;
    // releasing elsewhere cancels the click.
    bool pressed = false;
  };

  // What the custom decoration does on this platform and window system. Everything is false and empty with the
  // standard decoration, and where the custom one is unsupported (Wayland, whose GLFW backend exposes no way to start
  // a compositor move or resize).
  struct TitleBarCapabilities {
    // The custom decoration is in effect: the application should draw a title bar and set its layout.
    bool customTitleBar = false;

    // Hovering the maximize button opens the Windows 11 Snap Layouts flyout.
    bool snapLayouts = false;

    // The window system's own buttons stay visible and working (the macOS traffic lights), in systemControlsArea,
    // where the application should not draw. Empty in native fullscreen, where macOS shows them on its own bar.
    bool systemControls = false;
    TitleBarRect systemControlsArea;
  };

  // Press and release on the window buttons: a click is a press and a release on the same button.
  class TitleBarButtonTracker {
  public:
    // Records a press on a button hit; any other hit clears the pressed button.
    void press(WindowHit hit);

    // Returns the button clicked, if the release lands on the one pressed. Always clears the pressed button.
    [[nodiscard]] std::optional<TitleBarControl> release(WindowHit hit);

    void cancel();

    [[nodiscard]] std::optional<TitleBarControl> pressed() const;

  private:
    std::optional<TitleBarControl> m_pressed;
  };

  // Double-click detection for window systems that do not report one (X11): a second press within the interval and
  // distance of the first is a double click, and a third press starts over.
  class DoubleClickDetector {
  public:
    DoubleClickDetector(double interval,
                        float distance);

    // Records a press at a time in seconds and returns whether it completes a double click.
    [[nodiscard]] bool press(double time,
                             float x,
                             float y);

    void reset();

  private:
    double m_interval;
    float m_distance;
    std::optional<double> m_lastTime;
    float m_lastX = 0.0f;
    float m_lastY = 0.0f;
  };

} // namespace vke

#endif //VKE_TITLEBAR_H
