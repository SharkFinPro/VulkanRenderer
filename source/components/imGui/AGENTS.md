# AGENTS.md - ImGui

Agents load this file when they read a file in `source/components/imGui/`. It holds what a change here must keep.
The full notes are in [docs/architecture/imgui-and-windows.md](../../../docs/architecture/imgui-and-windows.md).

- The default dock split is built only when no dock tree exists or a percent changes, so a layout loaded before the
  first frame is kept. Don't rebuild it unconditionally.
- `setDockedWindowMinimumSize` floors are enforced by clamping dock node sizes after each frame's dock layout, since
  docking ignores ImGui size constraints.
- Detached windows are owned by ImGui's GLFW and Vulkan backends and presented in `ImGuiInstance::render`, before the
  swapchain pass is submitted. Multi-viewport stays off on Wayland and when presenting uses a queue family other
  than graphics.
- With viewports on, ImGui positions are screen positions, not main-window positions.
- The `Platform_CreateWindow`/`Platform_DestroyWindow` wrappers replace the backend's key/scroll callbacks on a
  detached window with ones that call ImGui's handler and then `Window`'s, and register the window with
  `Window::addInputWindow`. Keep both halves when touching them.
- DPI: text follows each window's monitor; style sizes follow the main window's content scale.
  The default font is loaded explicitly as the vector font, and the main scale goes into `style.FontScaleMain`, never
  `io.FontGlobalScale`; ImGui asserts if a scale change flips its implicit bitmap/vector choice.
  `getViewportDpiScale` applies hysteresis so a window straddling two monitors doesn't flip DPI every frame.
- The descriptor pool is sized for `maxTextures` shown textures whose image changes every frame, plus ImGui's own sets;
  a set is freed through the deferred destruction queue (`Texture`), never in place.
- `ImGuiInstance::shutdown()` (also the destructor) destroys the context and the backends, and the engine calls it after
  every texture has removed its ImGui descriptor set and before the device goes; later calls throw
  `std::logic_error`.
- A file that uses ImGui internals (the `DockBuilder*` API, for one) includes `imgui_internal.h` itself.
- ImGui's backends are used unpatched; their known issues (validation messages from detached window swapchains,
  per-frame Win32 calls) are listed in the design note. Don't filter those messages in the debug messenger.
