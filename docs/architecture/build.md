# Build

The root `AGENTS.md` summarizes this topic and links here. Read this file before changing the CMake setup, and
update it in the same change when that behavior moves. The modules live in `source/cmake/`.

## Presets and profiling

- `CMakePresets.json` has Ninja configure presets `vke-debug`, `vke-release` and `vke-profile`, each writing to
  `cmake-build-<preset>` (`cmake --preset vke-profile`, then `cmake --build cmake-build-vke-profile`). They are
  configure presets only: build presets would show up as extra IDE profiles.
- `vke-profile` is RelWithDebInfo plus the top-level-only `VKE_PROFILE` option, set before anything is added so every
  target gets it: on MSVC Release-level inlining (`/Ob2`) and `/DEBUG /OPT:REF /OPT:NOICF /INCREMENTAL:NO`, so each
  DLL and executable in `bin/` gets a PDB; on GCC/Clang frame pointers. It also turns on `VKE_SHADER_DEBUG_INFO`.

## Library and dependencies

- Built as a **shared library** (`BUILD_SHARED_LIBS ON`); on MSVC, `WINDOWS_EXPORT_ALL_SYMBOLS`.
- Dependencies are declared with `FetchContent` in `External.cmake`: GLFW 3.5.1, GLM 1.0.3, Assimp 6.0.6, stb (the
  commit the vcpkg port builds), ImGui 1.93.1 (the `v1.93.1-docking` tag), FreeType 2.15.0, meshoptimizer 1.3. Vulkan is
  `find_package`d. A fetched `imgui` is compiled as a local static target with the GLFW+Vulkan backends, and the backend
  headers are included as `<imgui_impl_vulkan.h>` because both paths put them on the include path. Under vcpkg (below)
  glfw, glm, assimp, freetype, meshoptimizer and imgui come prebuilt instead.
- The engine links the same target names in both paths: `glfw`, `assimp::assimp`, `glm::glm-header-only`,
  `freetype` and `meshoptimizer::meshoptimizer`. Configure prints one status line per package saying whether
  `find_package` or `FetchContent` supplied it.
- meshoptimizer is private to the engine: a fetched one is a static library inside the engine's. Only `ModelLod.cpp`
  includes it, and `source/CMakeLists.txt` gives its include path and definitions to that one source (`LINK_ONLY` for
  the rest), because a definition on the whole target would differ from what the tests that reuse the engine's
  precompiled header compile with.

- `Headers.cmake` copies public headers (`*.h`) into `include/VulkanEngine/` for external (FetchContent) consumers.
  The copies are not self-contained: their rooted includes resolve through the exported `source/` directory, so a
  consumer links the `VulkanEngine` target rather than only adding the copy directory to its include path. A
  consumer header at the same rooted path as an engine one (`utilities/Buffers.h`, say) would be picked instead.
  The mirror (`source/include/`) is git-ignored and refreshed by content, not timestamps, and copies whose source is
  gone are removed. A consumer that moves its pinned commit therefore gets the new headers on the next configure.
  An untracked mirror was stashed and restored by the FetchContent update step within the second of the checkout,
  and `file(COPY)`, which compares timestamps to the second, then kept the old copies.
- The library exports `source/` as a PUBLIC include directory. Engine files include each other by paths rooted
  there (`components/pipelines/Pipeline.h`, `utilities/Buffers.h`), never by `../`: MSVC opens the unnormalized
  `dir/../..` path, so a long relative include can pass MAX_PATH (260) in a deep consumer build directory (C1083)
  although the file exists. Same-directory and child-directory includes stay relative. Shader includes are separate.

## vcpkg

- A fresh build directory compiles glfw, assimp, freetype and imgui from source. With vcpkg in manifest mode they come from
  its binary cache instead. `FetchContent` stays as the fallback, both for a package vcpkg does not provide and when
  vcpkg fails.
- To enable it, set `VCPKG_ROOT` to a vcpkg clone and configure a fresh build directory: the choice is cached with
  the toolchain, so `-DVKE_USE_VCPKG=OFF` on an existing build directory changes nothing. Only when this repo is the
  top-level project and no toolchain was passed does the root `CMakeLists.txt` include `source/cmake/Vcpkg.cmake`
  before `project()`. That module runs `vcpkg install` for the manifest itself (bootstrapping vcpkg if needed) and,
  only if it succeeds, sets `$VCPKG_ROOT/scripts/buildsystems/vcpkg.cmake` as the toolchain and
  `VCPKG_MANIFEST_INSTALL` to OFF so the toolchain does not install again. If the install fails, it warns with the
  log location (`vcpkg-manifest-install.log` in the build directory) and sets no toolchain: every package then comes
  from `FetchContent`. A successful install leaves a stamp (manifest, triplet, options) in the build directory, so a
  reconfigure with nothing changed does not run vcpkg again.
- Two cases are errors instead of a fallback. `-DVKE_VCPKG_REQUIRED=ON` (default OFF) turns every warning above into a
  `FATAL_ERROR`: a failed install, an unknown triplet, or a missing `VCPKG_ROOT` while `VKE_USE_VCPKG` is on. CI sets
  it, so a vcpkg failure cannot pass as a green source build. A toolchain you pass yourself bypasses the module, so
  the option does not apply then. Independently, when the build directory already uses vcpkg (the toolchain is
  cached) and vcpkg then becomes unusable (a failed reinstall, an unset or invalid `VCPKG_ROOT`, an unknown triplet),
  the cached toolchain would keep resolving packages against the stale `vcpkg_installed`, so this is always a
  `FATAL_ERROR`: fix the problem or configure a fresh build directory, with `-DVKE_USE_VCPKG=OFF` if you do not want
  vcpkg.
- The clone needs the git history of the pinned versions, so clone it fully: a shallow clone lacks it, and a
  blobless one fetches it lazily during configure.
- With a toolchain, `External.cmake` adds `FIND_PACKAGE_ARGS` (`CONFIG GLOBAL`) to the glm, assimp, freetype and
  meshoptimizer declares, and to glfw and imgui except on Linux, so `find_package` runs first and `FetchContent` only
  when it fails. Without a toolchain nothing is looked up, so a system or Homebrew copy is never picked up by accident.
  `GLOBAL` lets `tests/`, a sibling of `source/`, see the targets. Configure prints which way each package was supplied.
- stb comes from the port, found with `find_package(Stb)` (a find module: `External.cmake` calls it itself, since
  `FIND_PACKAGE_ARGS` cannot) and exposed as `VKE_STB_INCLUDE_DIR`, with `FetchContent` as the fallback. stb has no
  release tags, so vcpkg versions it by date (`version-date` in `vcpkg.json`) and the fetched copy is pinned to the
  commit that port builds, with no `GIT_SHALLOW`: a shallow fetch of a commit that is not the branch tip fails on GitHub.
  `vcpkgPins` checks that `External.cmake` names the override's date and the fetched commit
  (`vcpkg stb <date> <commit>`).
- imgui comes from the port with the `docking-experimental` and `glfw-binding` features (the docking branch at the same
  release the fetched tag names), with the Vulkan backend compiled by `External.cmake` from a second fetch of that tag
  (`imgui_backends`). The port's `vulkan-binding` feature is left off: it installs vcpkg's Vulkan loader, which
  `find_package(Vulkan)` would then prefer to the SDK (or MoltenVK). `imgui` is an interface target over
  `imgui::imgui` and the backend.
- On Linux glfw and imgui stay on `FetchContent` (the manifest lists both as `!linux`, and neither is looked up with
  `find_package`, so a system libglfw3-dev cannot stand in; imgui's `glfw-binding` would pull in the port's glfw beside
  the fetched one): the vcpkg port builds X11 only unless its `wayland` feature builds Wayland from source, while the
  fetched glfw 3.5.1 build has both backends.
- Triplets chosen by the root are dynamic because the engine is a shared library (`BUILD_SHARED_LIBS ON`), and an
  application that calls glfw itself must share the instance the engine initialized: a static glfw in both would split
  its global state. `Vcpkg.cmake` picks `<arch>-windows` (the architecture of the compiler environment),
  `<arch>-linux-dynamic` or `<arch>-osx-dynamic`, reading the architecture with `uname -m` because
  `CMAKE_HOST_SYSTEM_PROCESSOR` is empty before `project()`. `VCPKG_TARGET_TRIPLET` and `VCPKG_DEFAULT_TRIPLET` win.
  A toolchain you pass yourself uses vcpkg's defaults, which on Linux and macOS are static. On Windows vcpkg copies
  the DLLs next to each executable. Elsewhere the root appends `vcpkg_installed/<triplet>/lib` to the rpath after
  `$ORIGIN` (`@executable_path` on macOS), so the executables in `bin/` find vcpkg's libraries.
- The vcpkg ports are not identical to the fetched builds: the assimp port builds every importer and exporter where
  the fetched build has only glTF and OBJ, and freetype's optional features differ (the manifest turns the port's defaults off, while the fetched
  build uses whatever it finds). Treat the vcpkg build as a superset.
- `vcpkg.json` pins each library (`overrides`) to the version `External.cmake` fetches (a `-docking` tag suffix is ignored; stb's date and commit are matched by the comment above its
  declare). The `vcpkgPins` headless check fails when they drift, when a manifest dependency has no override, when a dependency and
  the declares that are looked up with `find_package` do not match, or when imgui is not the docking branch on both
  sides (and `imgui_backends` fetches the same tag), or when the imgui dependency lacks `docking-experimental` or
  `glfw-binding` or uses `vulkan-binding`. Bump a tag and its override together, and move `builtin-baseline` to a vcpkg commit that has the new
  versions.
- The binary cache is vcpkg's default or `VCPKG_BINARY_SOURCES`.
- CI clones vcpkg at the baseline and bootstraps it, but caches only the binary cache directory, not the clone. It
  restores the newest cache for the OS, and an explicit step right after configure saves a new one when the hash of
  the cached file names changed (so an image or compiler update that changes ABI hashes is saved), whether or not the
  build and tests then pass. CI builds Release only, so it selects the release-only overlay triplets in
  `source/cmake/vcpkg-triplets/` (`x64-windows-release`, `x64-linux-dynamic-release`, `arm64-osx-dynamic-release`;
  each includes vcpkg's own triplet and sets `VCPKG_BUILD_TYPE release`) with `VCPKG_OVERLAY_TRIPLETS` and
  `VCPKG_TARGET_TRIPLET`. That roughly halves the cold port build time and the cache size. Local builds keep the
  normal triplets, since they also build Debug. The release workflow job copies vcpkg's shared libraries from
  `vcpkg_installed` into `bin/` on Linux and macOS before zipping.
- vcpkg reads only the top-level manifest. An application that adds the engine must list `glm`, `glfw3`, `assimp`,
  `freetype`, `meshoptimizer` and `imgui` (features `docking-experimental` and `glfw-binding`) in its own `vcpkg.json`
  to use vcpkg for them. Any it omits are built by `FetchContent` as before.

## Compiler cache in CI

CI compiles through ccache, which the Windows job downloads at a pinned version because it needs the MSVC precompiled
header support of 4.14.4. Every run restores the newest cache for its OS, compiler and build type, and only a push to
`main` saves one, so a pull request recompiles what differs from `main`. "Report the compiler cache" in the job log
shows the hit rate. A change to a header in the precompiled header recompiles everything that uses it. Shaders are not
cached. Pushes to `release` do not use the cache, so published binaries are compiled from scratch. The launcher is
passed on CI's configure command line only, so local builds are unaffected.

## Shaders

- `CompileShaders.cmake` globs `source/shaders/**` and compiles each to `bin/assets/shaders/...spv` via
  `glslangValidator --target-env vulkan1.3` (include dir `shaders/include`); the `Shaders` target is a build
  dependency of `VulkanEngine`. Because it globs, a new shader file needs a CMake reconfigure. Every shader depends on
  every `*.glsl` include under `shaders/`, so editing an include recompiles them all.
- The `VKE_SHADER_DEBUG_INFO` option (default OFF, defined in `CompileShaders.cmake` so a host application adding the
  engine can set it) adds `-gVS`, embedding source and line info in the SPIR-V for GPU profilers and capture tools,
  at about 3x the `.spv` size. `*.spv` is git-ignored.
- With debug info on, each shader is first preprocessed (`PreprocessShader.cmake`, run with `cmake -P` because
  `glslangValidator -E` writes to stdout) into `<name>.pp.<stage>` under the build tree (`preprocessedShaders/`, not
  with the shipped `.spv` files), and that file is compiled with `-S <stage>`. glslang attributes struct members of an
  `#include`d file to the including file's debug source, which spirv-val rejects (KhronosGroup/glslang#4394). The
  step drops the `#line` directives, so the one flattened source embeds all the text and every debug line points into
  it (line numbers are those of the flattened file); kept, they would point at the original files, whose text glslang
  doesn't embed. Remove the step once glslang fixes it. With debug info off the shader compiles in one step.
- That debug info can use `OpExtInstWithForwardRefsKHR`, so the device enables
  `VK_KHR_shader_relaxed_extended_instruction` and its `shaderRelaxedExtendedInstruction` feature whenever the GPU
  offers them (optional, never required).

## Assets

Assets are copied to `bin/assets/` at configure time (`Assets.cmake`, plus the root copying `tests/assets/`). Runtime
asset paths are relative (e.g. `assets/textures/white.png`), so executables must run from `bin/`.

## Precompiled header

`VulkanEngine` has a private precompiled header (Vulkan-Hpp, GLM, common standard headers) that every test reuses
(`REUSE_FROM`); reuse needs identical compile options, hence the tests' PIC flag and the library's empty
`DEFINE_SYMBOL`. Add only stable third-party or standard headers, never engine headers;
`-DCMAKE_DISABLE_PRECOMPILE_HEADERS=ON` catches includes it hides.
