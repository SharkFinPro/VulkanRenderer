# Custom title bars

The root `AGENTS.md` summarizes this topic and links here. Read this file before changing the code it describes,
and update it in the same change when that behavior moves. It covers the custom window decoration: the public API in
`Window` and `TitleBar.h`, and its per-window-system backends in `source/components/window/chrome/`. The rest of
`Window` is in [imgui-and-windows.md](imgui-and-windows.md).

## What it is

With `EngineConfig::Window::decoration = WindowDecoration::custom`, the window system draws no title bar and the
application draws its own, anywhere in the window, with any UI. The application tells the engine where its caption,
its minimize, maximize and close buttons and its own controls inside the caption are; the engine has the window
system treat those parts as a real title bar. Moving, edge resizing, snapping, double-click maximize and the window
buttons are then the window system's own behavior, not an imitation of it. The standard decoration (the default) is
unchanged.

## Using it

```cpp
vke::EngineConfig config;
config.window.decoration = vke::WindowDecoration::custom;
vke::VulkanEngine renderer(config);
const auto window = renderer.getWindow();

while (renderer.isActive())
{
  // Draw the bar with any UI, then report where everything is, in content coordinates (as Window::getCursorPos;
  // with ImGui, an item's rectangle less the main viewport's position).
  const std::array<vke::TitleBarRect, 1> menu {{ menuRect }};
  window->setTitleBarLayout({
    .caption = { 0.0f, 0.0f, width, barHeight },
    .minimizeButton = minimizeRect,
    .maximizeButton = maximizeRect,
    .closeButton = closeRect,
    .interactive = menu // clicks here reach the application, not the window system
  });

  // Draw each window button from the engine's state; the engine handles the click itself.
  const vke::TitleBarControlState close = window->getTitleBarControlState(vke::TitleBarControl::close);
  drawCloseButton(closeRect, close.hovered, close.pressed);

  renderer.render();
}
```

- Set the layout every frame, or whenever it moves. Rectangles are half-open; empty ones are absent. The buttons and
  the interactive rectangles take precedence over the caption they sit in. Until a layout is set, the window is all
  client area (it can still be resized).
- The window buttons are not the application's buttons: draw them as plain visuals from `getTitleBarControlState`
  (hovered, pressed). The engine runs the click natively, and a close goes through `CloseRequestEvent`, so a
  listener can still veto it. On Windows the application never sees the mouse over a button at all, which is what
  lets Windows show Snap Layouts.
- `Window::minimize`, `maximize`, `restore`, `toggleMaximize`, `isMinimized` and `isMaximized` work with either
  decoration, and `WindowStateEvent` reports every minimize, maximize and restore, whoever caused it.
- `getTitleBarCapabilities()` says what holds where the application runs: `customTitleBar` (false where the
  decoration fell back to standard), `snapLayouts`, and `systemControls` with `systemControlsArea`, the part of the
  bar the window system's own buttons occupy (the macOS traffic lights), to leave free.
- The decoration is chosen at creation; `getDecoration()` reports the one in effect.
- `tests/customTitleBar` is the reference: an ImGui bar (`BeginViewportSideBar`, so the dockspace sits below it) with
  a menu button and the three window buttons, the same code on every platform.

## What each platform does

| | Windows | macOS | X11 | Wayland |
|-|---------|-------|-----|---------|
| Custom decoration | yes | yes | yes, with an EWMH window manager | no: stays standard |
| Move by the caption | native move loop | AppKit window drag | the window manager's | - |
| Resize | inside the client edges (the sizing frame's width) | AppKit's own edges | inside the client edges (6 px times content scale) | - |
| Double-click the caption | maximize or restore | the user's Dock setting (zoom, minimize, nothing) | maximize or restore (0.4 s) | - |
| Snap | Aero Snap; Snap Layouts on Windows 11 | tiling, Spaces | the window manager's | - |
| Window system buttons | none | traffic lights kept by default | none | - |

### Windows

GLFW creates the window undecorated, so its size math assumes no frame. The backend (a comctl32 subclass) puts back
the styles Windows keys window management on: `WS_CAPTION`, `WS_THICKFRAME`, `WS_MINIMIZEBOX`, `WS_MAXIMIZEBOX` and
`WS_SYSMENU`, and so Aero Snap, Win+arrow keys, the minimize and maximize animations and the system menu. Then:

- `WM_NCCALCSIZE` makes the client area the whole window, which keeps GLFW's no-frame assumption true. A maximized
  window is held to its monitor's work area (GLFW already sizes undecorated maximized windows to it).
- `WM_NCHITTEST` answers from the layout: `HTCAPTION`, `HTMINBUTTON`, `HTMAXBUTTON`, `HTCLOSE`, the resize codes on
  the border, else `HTCLIENT`. Returning `HTMAXBUTTON` is what Windows 11 needs to open Snap Layouts on hover.
- Presses on the button codes are handled here and not passed on, since Windows would otherwise track them as
  classic caption buttons and paint one. A click posts the same `WM_SYSCOMMAND` the standard buttons send.
- `DwmExtendFrameIntoClientArea` with a one-pixel margin brings back the DWM shadow, and Windows 11 rounds the
  corners. `DwmDefWindowProc` is not needed: DWM draws no caption buttons here.
- Resize borders are inside the client area, as wide as the sizing frame Windows would give the window at its DPI;
  `GLFW_SCALE_TO_MONITOR` and per-monitor DPI changes work as with the standard decoration.
- On Windows 10, everything but Snap Layouts works the same.

### macOS

The window keeps its titled style, so AppKit still provides rounded corners, the shadow, edge resizing, Mission
Control, Spaces and native fullscreen. The content view is stretched under a transparent, untitled title bar
(`NSWindowStyleMaskFullSizeContentView`, `titlebarAppearsTransparent`, `NSWindowTitleHidden`). A transparent view
over GLFW's content view claims only the caption and button points; a caption press starts
`performWindowDragWithEvent:`, and a double click does what the user chose for title bars in Desktop & Dock
(`AppleActionOnDoubleClick`). Every other point falls through to GLFW.

The traffic lights stay by default; `EngineConfig::Window::showSystemControls = false` hides them, and the
application's own buttons then miniaturize, zoom and close. The green traffic light keeps native fullscreen. In native
fullscreen, macOS shows its own title bar on hover and the custom one is all client area.

### X11

The window is undecorated. A press on the caption or the resize border is handed to the window manager with
`_NET_WM_MOVERESIZE` (EWMH), which then moves or resizes the window with its own snapping and keyboard handling.
That press never reaches ImGui (the backend's mouse callback chains in after ImGui's), and its release goes to the
window manager, so `Window::buttonIsPressed` ignores the button until its next real event. The custom decoration is
used only when the window manager lists `_NET_WM_MOVERESIZE` in `_NET_SUPPORTED`; otherwise the window stays
standard. X11 has no resize cursor over a client area, so the engine has ImGui show one over the border.

### Wayland

Not supported: GLFW keeps the `xdg_toplevel` and the input serial that `xdg_toplevel.move` and `.resize` need to
itself (GLFW 3.5 exposes only the `wl_surface`), so no client-drawn caption could move or resize the window. The
window keeps the compositor's or libdecor's decorations, and `getTitleBarCapabilities().customTitleBar` is false. An
application that needs its own bar can run on XWayland by calling `glfwInitHint(GLFW_PLATFORM, GLFW_PLATFORM_X11)`
before constructing the engine (`customTitleBar --x11`).

## Limits

- Dragging and resizing on Windows run Windows' modal move loop, so frames stop until the mouse is released, as with
  the standard decoration.
- A maximized window that fills a monitor with an auto-hidden taskbar can cover the taskbar's reveal edge.
- Detached ImGui windows keep their own decorations; the custom decoration is the main window's.

## Validation

- `titleBarHitTest` (headless) covers the hit test, the button click tracking, double-click detection and the
  `_NET_WM_MOVERESIZE` directions.
- On Windows 11 the reference app's window was checked through the window system: its styles, the client area being
  the whole window, `WM_NCHITTEST` for every region and border, maximize, restore and minimize by the button messages
  Windows sends, a press released on another button doing nothing, the maximized client filling the work area, and
  close going through the close request. The Snap Layouts flyout itself needs a real hover over the maximize button.
- X11 is built by CI, and macOS was until its runners became unavailable (the macOS job is off the CI matrix for now);
  their runtime behavior, Wayland's fallback, Windows 10 and multi-monitor DPI moves are not yet checked on hardware.
