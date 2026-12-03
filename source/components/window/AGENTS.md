# AGENTS.md - Window

Agents load this file when they read a file in `source/components/window/`. It holds what a change here must keep.
The full notes are in [docs/architecture/imgui-and-windows.md](../../../docs/architecture/imgui-and-windows.md); the
present mode is in [docs/architecture/frame-pacing.md](../../../docs/architecture/frame-pacing.md).

- Pure logic stays engine-independent with a headless test: `WindowPlacement` (test `windowPlacement`) and
  `PresentMode.cpp`'s `choosePresentMode` (test `presentMode`), whose fallback order ends in FIFO.
- Closing is a request: the close button (and Escape only with `EngineConfig::Window::closeOnEscape`) emits
  `CloseRequestEvent`, and a listener may veto with `cancelClose()`. Don't close the window directly.
- A config-derived windowed size (window created fullscreen) is scaled by the monitor content scale once, only on
  Windows and X11 (`m_windowedSizeIsConfig`, chosen in `chooseLeaveFullscreenRect`); a size read from a live window is
  restored as is. The scaled size truncates like GLFW's and is clamped to the work area; the client area is clamped,
  so the frame may overhang.
- `Window::shutdown()` (also the destructor) destroys the GLFW window, and the engine calls it before `glfwTerminate`;
  a `Window` the application keeps then reads as closed and does nothing.
- The swapchain follows a fullscreen switch through the framebuffer resize, not a separate path.
- Wayland reports no window position: code that reads one needs the primary-monitor fallback.
- Detached ImGui windows are input windows too (`addInputWindow`/`removeInputWindow`). `removeInputWindow`
  synthesizes the release of a key pressed there, because GLFW delivers none for a window it is about to destroy.
