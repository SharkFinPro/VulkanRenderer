# AGENTS.md - CMake modules

Agents load this file when they read a file in `source/cmake/`. It holds what a change here must keep. The full
notes are in [docs/architecture/build.md](../../docs/architecture/build.md).

- `Sources.cmake` lists every engine source and header explicitly, in grouped lists (no globs), with an
  existence-check loop. Every new engine file is registered there.
- Dependencies are added only through `FetchContent` in `External.cmake`, and only with the maintainer's approval.
  When vcpkg has the library, it is also added to the root `vcpkg.json` with an override equal to its `GIT_TAG` (stb:
  a `version-date` named in the comment above its declare, with the commit that port builds), and its
  declare gets `FIND_PACKAGE_ARGS ... GLOBAL` under `VCPKG_TOOLCHAIN`. The `vcpkgPins` check fails on a mismatch.
- `Vcpkg.cmake` runs before `project()` and sets a toolchain only after its own `vcpkg install` succeeded; keep that
  failure path, which is what makes `FetchContent` a real fallback.
- Link the same target names in both paths: `assimp::assimp`, `glm::glm-header-only`, `glfw`, `freetype`,
  `meshoptimizer::meshoptimizer` (private, given to `ModelLod.cpp` alone), `imgui` (an interface target over the port's
  `imgui::imgui` and a Vulkan backend compiled from `imgui_backends`, since the
  port's `vulkan-binding` would install a Vulkan loader that shadows the SDK). stb has no target: its port is a find
  module, so `VKE_STB_INCLUDE_DIR` holds its include directory either way. Tests link the targets, so vcpkg ones must
  be `GLOBAL`. imgui is the docking branch either way, and engine code includes its backends as
  `<imgui_impl_vulkan.h>`.
- `CompileShaders.cmake` globs the shaders, so adding or removing one needs a reconfigure. It defines
  `VKE_SHADER_DEBUG_INFO` itself so a host application adding the engine can set it.
- `Headers.cmake` copies `*.h` into `include/VulkanEngine/` for FetchContent consumers. The mirror is git-ignored, synced by content and pruned of stale copies.
- `source/` is exported as a PUBLIC include directory, and engine files include each other by paths rooted at it
  (`utilities/Buffers.h`), never `../`, so consumers compiling through the header copies stay under MAX_PATH. The
  copies therefore need that directory, which consumers get by linking the target.
- Build for consumers too: use paths relative to `CMAKE_CURRENT_SOURCE_DIR`, not `CMAKE_SOURCE_DIR`, which is the
  consumer's root under FetchContent.
- With `VKE_SHADER_DEBUG_INFO` on, shaders compile in two steps (`PreprocessShader.cmake`, then `-gVS` on the
  preprocessed file) to dodge KhronosGroup/glslang#4394. Keep the off path a single plain `glslangValidator` call, and
  keep the preprocess step portable (`cmake -P`, no shell redirection).
