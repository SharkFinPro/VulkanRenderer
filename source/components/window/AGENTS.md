# AGENTS.md - Window

Agents load this file when they read a file in `source/components/window/`. It holds what a change here must keep.
The full notes are in [docs/architecture/imgui-and-windows.md](../../../docs/architecture/imgui-and-windows.md); the
present mode is in [docs/architecture/frame-pacing.md](../../../docs/architecture/frame-pacing.md).

- Pure logic stays engine-independent with a headless test: `WindowPlacement` (test `windowPlacement`),
  `PresentMode.cpp`'s `choosePresentMode` (test `presentMode`), whose fallback order ends in FIFO, and
  `SurfaceFormat.cpp`'s `chooseSurfaceFormat` (test `surfaceFormat`).
- Closing is a request: the close button (and Escape only with `EngineConfig::Window::closeOnEscape`) emits
  `CloseRequestEvent`, and a listener may veto with `cancelClose()`. Don't close the window directly.
- A config-derived windowed size (window created fullscreen) is scaled by the monitor content scale once, only on
  Windows and X11 (`m_windowedSizeIsConfig`, chosen in `chooseLeaveFullscreenRect`); a size read from a live window is
  restored as is. The scaled size truncates like GLFW's and is clamped to the work area; the client area is clamped,
  so the frame may overhang.
- `Window::shutdown()` (also the destructor) destroys the GLFW window, and the engine calls it before `glfwTerminate`;
  a `Window` the application keeps then reads as closed and does nothing.
- Process events only through `EventPump` (`Window::update`, `Window::waitForEvents`), never by calling
  `glfwPollEvents` or `glfwWaitEvents`: on Windows the frame loop also runs while a window's modal move loop is
  suspended, and pumping past it takes that loop's input. `removeInputWindow` comes before a window is destroyed, and
  `Window::shutdown` drops the pump first, because a suspended loop is inside the window's procedure.
- The swapchain follows a fullscreen switch through the framebuffer resize, not a separate path.
- The custom decoration ([custom-title-bars.md](../../../docs/architecture/custom-title-bars.md)): platform code lives
  only in `chrome/`, one backend per window system behind `WindowChrome`, and no native type reaches a public header.
  The hit test is `TitleBar.cpp` (test `titleBarHitTest`). On Windows the client area stays the whole window, which
  GLFW's undecorated size math relies on; never pass a press on a button hit code to `DefWindowProc`.
- Wayland reports no window position: code that reads one needs the primary-monitor fallback.
- Detached ImGui windows are input windows too (`addInputWindow`/`removeInputWindow`). `removeInputWindow`
  synthesizes the release of a key pressed there, because GLFW delivers none for a window it is about to destroy.
