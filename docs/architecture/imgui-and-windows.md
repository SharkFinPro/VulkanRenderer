# ImGui and windows

The root `AGENTS.md` summarizes this topic and links here. Read this file before changing the code it describes,
and update it in the same change when that behavior moves. It covers `Window` (`source/components/window/`) and
`ImGuiInstance` (`source/components/imGui/`); each view's input gating is in [rendering.md](rendering.md).

## Window

- `Window` wraps GLFW. `Window::setFullscreen` switches between windowed and fullscreen at runtime
  (`glfwSetWindowMonitor` at the current video mode of the monitor the window overlaps most, so no mode change),
  restores the previous windowed placement on the way back (recentered when that placement is no longer on any
  monitor; the pure placement math is `WindowPlacement`, headless test `windowPlacement`), and emits
  `FullscreenChangeEvent`. The swapchain follows through the usual framebuffer resize.
- A window created fullscreen remembers only its configured size, flagged as config-derived. Leaving fullscreen the
  first time scales it by the content scale of the monitor it leaves (`centerScaledInArea`, truncated like GLFW, then
  centered), as `GLFW_SCALE_TO_MONITOR` sizes a windowed creation, so both starts give the same window. The client
  size is clamped to the work area; the frame and title bar sit outside it and may still overhang. The choice between
  this, the remembered placement and plain centering is `chooseLeaveFullscreenRect`. This applies only on Windows and
  X11; on macOS and Wayland window sizes are already in points and the size is used as is. Entering fullscreen from a windowed window replaces the flagged size with the real one, which is restored
  without scaling.
- Wayland reports no window position, so there it uses the primary monitor and recenters on the way back, and
  restoring a maximized window's normal size is exact only where restoring is synchronous (Windows).
- The custom decoration, where the application draws its own title bar, is in
  [custom-title-bars.md](custom-title-bars.md). `WindowStateEvent` reports minimize, maximize and restore.
- Closing is a request, not a command: the window system's close button (and Escape, only when
  `EngineConfig::Window::closeOnEscape` is set) emits `CloseRequestEvent`, and a listener can veto with
  `Window::cancelClose()`.

## Frames while a window moves or resizes

Windows runs a modal loop inside `DefWindowProc` for as long as the user drags a window's title bar or edge, so a plain
`glfwPollEvents` would not return until the button is released. `Window` therefore processes events through an
`EventPump` (`source/components/window/eventPump/`), and the application's frame loop carries on unchanged through a
move or resize, with either decoration:

- The Windows pump makes the GLFW call on a fiber of the frame loop's thread (`Win32ResumableCall`, headless test
  `resumableCall`). While a modal loop runs, a window subclass suspends the call, `Window::update()` returns, a frame is
  drawn, and the next `update()` carries on inside the modal loop. Moving and snapping stay Windows' own.
- The turn comes from `WM_PAINT`, which the pump requests again each time (`RDW_INTERNALPAINT`). Windows delivers it only
  once no input is waiting, so each frame sees all pending input and the frame rate is not tied to a timer. Two
  fallbacks cover its absence: a timer, and `WM_MOVING`/`WM_SIZING` once input has kept the loop busy for 8 ms.
- After a press on the caption, Windows waits up to half a second for the mouse to move before the modal loop starts.
  The pump posts a mouse move to end that wait.
- Event listeners run on the fiber's stack but on the same thread, and what they throw reaches the caller of `update()`.
- Destroying a window, or the engine, during its move or resize first cancels the modal loop (`removeInputWindow`,
  `Window::shutdown`). What a listener throws then reaches the next `update()`, since the teardown must finish.
- Detached windows are covered too: `addInputWindow` registers them with the pump.

X11 and Wayland leave moves and resizes to the window manager, so there the pump calls GLFW directly. So it does on
macOS, where AppKit still holds the event call during a live resize and frames stop until it ends. On Windows, an open
system menu (Alt+Space, or a right-click on the caption) still holds the frame loop until it closes.

## Swapchain format

The engine writes finished display colors, in either [lighting space](rendering.md#lighting-space), so the swapchain
must present the values unchanged. An sRGB format would encode them a second time and wash the image out, and some
drivers list one first. `chooseSurfaceFormat`
(`SurfaceFormat.h`, headless test `surfaceFormat`) therefore picks an 8-bit UNORM format with the sRGB nonlinear color
space, in either channel order, and takes the surface's first entry only when there is none. The format and color space
are printed when the first swapchain is made and again only if a rebuild changes them, with a warning when the fallback
was taken.

The swapchain pass's pipelines (`offscreenToSwapchain` and ImGui's) are built once for the first swapchain's format and
are not rebuilt if a later swapchain has another.

## Dockspace and layout

- `ImGuiInstance` integrates Dear ImGui (docking) with a configurable dockspace and the views' windows
  ([rendering.md](rendering.md)).
- The dockspace builds its default split (the `set*DockPercent` values, then `dock*` placement) only when no dock
  tree exists yet or a percent changes, so a layout an application loads before the first frame (`imgui.ini`, or
  `LoadIniSettingsFromMemory` from `EngineConfig::ImGui::styleSetup`) is kept; the `dock*` helpers are then no-ops,
  and an application restoring a layout should not set percents.
- Docking ignores ImGui size constraints, so `setDockedWindowMinimumSize` floors are enforced by clamping dock node
  sizes right after each frame's dock layout.

## Textures in ImGui windows

- `Texture::getImGuiTexture` gives the `ImTextureID` of a texture for the frame being built: the descriptor set the
  backend made for its image. When the texture's [mip levels change](resources.md#resident-levels) the image is another
  one and so is the id, so an application asks each frame instead of keeping it. Nothing is allocated while the image
  stays the same.
- The windows of a frame are recorded in that frame or not at all, so the replaced set is retired with its image and
  freed once that frame has finished on the GPU.
- The sets come from a pool of `ImGuiInstance`, sized for `EngineConfig::ImGui::maxTextures` textures: each can have a
  set for its image and one for each frame in flight that drew another, which is what a change in every frame makes.
  ImGui's samplers and font atlas have room of their own. Beyond that the call throws `std::runtime_error` naming the
  setting. Views take nothing from it ([rendering.md](rendering.md#renderingmanager-and-views)).
- A view the application places itself is submitted with a placeholder `ImTextureID` that the engine replaces before
  `ImGui::Render` ([rendering.md](rendering.md#application-placed-views)).

## Detachable windows (multi-viewport)

- With the dockspace and `EngineConfig::ImGui::detachableWindows` (on by default), windows dragged out of the main
  window become OS windows through ImGui's multi-viewport support: the ImGui GLFW and Vulkan backends own those
  windows and their swapchains, and they are submitted and presented in `ImGuiInstance::render`, before the swapchain
  pass is submitted. ImGui positions are then screen positions, not main-window positions.
- It stays off on Wayland and when presenting uses a queue family other than graphics.
- With it on, text follows the DPI of each window's monitor (`ConfigDpiScaleFonts`/`ConfigDpiScaleViewports`), while
  style sizes such as padding follow the main window's content scale, which ImGui can't yet apply per monitor.
  `ImGuiInstance::getViewportDpiScale` chooses each window's DPI with hysteresis, because rescaling a window
  straddling two monitors would otherwise flip its DPI every frame, and ImGui's windows are created without GLFW's
  scale-to-monitor hint so only ImGui resizes them.
- `ImGuiInstance` loads the default font explicitly as ImGui's vector font right after creating the context, because
  `AddFontDefault()` chooses between the bitmap and vector fonts from the font scale at load time and a Debug build
  asserts on the second frame if a later scale change would flip that choice. The main window's content scale goes into
  `style.FontScaleMain` (divided by the monitor scale when `ConfigDpiScaleFonts` is on, which puts per-monitor DPI in
  `FontScaleDpi`); `io.FontGlobalScale` is obsolete and stays untouched. A content scale change arrives mid-frame
  (events are polled at the start of `render()`), so the restyle waits for the next `createNewFrame`, before
  `ImGui::NewFrame`, and no frame mixes the old and new scale.

## Input on detached windows

- ImGui's own GLFW backend installs only its own key/scroll callbacks on a detached viewport's window (no chaining,
  unlike the main window's), so `ImGuiInstance` wraps `Platform_CreateWindow`/`Platform_DestroyWindow` to replace
  them with ones that call ImGui's handler and then `Window::handleSecondaryWindowKey`/`handleScroll`, and registers
  the window with `Window::addInputWindow` so `Window::buttonIsPressed` also polls it (mouse buttons need no callback:
  GLFW tracks per-window press state independent of one).
- GLFW never delivers a release for a window it is about to destroy, so `Window` records which input window last
  pressed a key and `removeInputWindow` synthesizes that key's release before the window goes away, the same fix
  ImGui's own backend applies to its internal state for the same reason.
- `MousePicker` reads the cursor in absolute screen coordinates for the same reason ([mouse-picking.md](mouse-picking.md)).

## Known issues left in ImGui's backends

ImGui is the `docking` branch at a release tag (`External.cmake`, built from the vcpkg port where it supplies imgui)
and is not patched. Two backend behaviors are known and left in place; each fix belongs upstream, after which a bump
of the tag picks it up.

- **Detached window swapchains (Vulkan backend).** With dynamic rendering, `imgui_impl_vulkan.cpp`'s per-frame
  barrier transitions each swapchain image from `PRESENT_SRC_KHR` to `COLOR_ATTACHMENT_OPTIMAL`, but a new
  swapchain's images start `UNDEFINED`, so the validation layer reports `VUID-vkCmdDraw-None-09600` once per image
  each time a detached window's swapchain is created or resized (three for a new window). The 1.4.363 SDK's layer
  reports the same mismatch at `vkQueueSubmit` instead ("expects VkImage ... to be in layout
  VK_IMAGE_LAYOUT_PRESENT_SRC_KHR--instead, current layout is VK_IMAGE_LAYOUT_UNDEFINED"). Nothing visible goes wrong
  on tested drivers. The fix is to use `VK_IMAGE_LAYOUT_UNDEFINED` as that barrier's old layout, which is valid
  because the attachment is always cleared; it removes the messages. Ignore these when reading validation output
  with detached windows.
- **Per-frame Win32 calls (GLFW backend).** `ImGui_ImplGlfw_NewFrame` calls `ImGui_ImplGlfw_UpdateMonitors` every
  frame, and `glfwSetWindowAttrib(GLFW_MOUSE_PASSTHROUGH)` runs for every viewport every frame; GLFW turns the latter
  into `SetWindowLong`/`SetLayeredWindowAttributes` calls even when the value is unchanged, about a sixth of the
  CPU time of a small app. The fix is to set the attribute only when it differs from `glfwGetWindowAttrib`, and to
  refresh monitors only after the monitor callback fired (work areas can change without one, so that half needs
  care).
