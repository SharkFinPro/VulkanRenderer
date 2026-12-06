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
- Dependencies are declared with `FetchContent` in `External.cmake`: GLFW 3.4, GLM 1.0.1, Assimp 6.0.2, stb (master),
  ImGui (docking), FreeType 2.14.1. Vulkan is `find_package`d. `imgui` is compiled as a local static target with the
  GLFW+Vulkan backends. Under vcpkg (below) glfw, glm, assimp and freetype come prebuilt instead.
- The engine links the same target names in both paths: `glfw`, `assimp::assimp`, `glm::glm-header-only` and
  `freetype`. Configure prints one status line per package saying whether vcpkg or `FetchContent` supplied it.

## vcpkg

- A fresh build directory compiles glfw, assimp and freetype from source. With vcpkg in manifest mode they come from
  its binary cache instead. `FetchContent` stays as the fallback for each package.
- To enable it, set `VCPKG_ROOT` to a vcpkg clone and configure a fresh build directory: a toolchain is read on the
  first configure only. The root `CMakeLists.txt` then uses `$VCPKG_ROOT/scripts/buildsystems/vcpkg.cmake`, but only
  when this repo is the top-level project and no toolchain was passed. `-DVKE_USE_VCPKG=OFF` forces `FetchContent`.
  The clone needs the git history of the pinned versions, so clone it fully: a shallow clone lacks it, and a
  blobless one fetches it lazily during configure.
- With a toolchain, `External.cmake` adds `FIND_PACKAGE_ARGS` (`CONFIG GLOBAL`) to those four declares, so
  `find_package` runs first and `FetchContent` only when it fails. Without one nothing is looked up, so a system or
  Homebrew copy is never picked up by accident. `GLOBAL` lets `tests/`, a sibling of `source/`, see the targets.
- `imgui` and `stb` always use `FetchContent`: imgui tracks the docking branch head and the engine compiles its GLFW
  and Vulkan backends itself, and stb is header-only at master. On Linux glfw also stays on `FetchContent` (the
  manifest lists `glfw3` as `!linux`): the vcpkg port builds X11 only unless its `wayland` feature builds Wayland from
  source, while the fetched glfw 3.4 build has both backends.
- Triplets are dynamic because the engine is a shared library (`BUILD_SHARED_LIBS ON`), and an application that calls
  glfw itself must share the instance the engine initialized: a static glfw in both would split its global state. The
  Windows default `x64-windows` is dynamic. On Linux and macOS the root defaults `VCPKG_TARGET_TRIPLET` to
  `x64-linux-dynamic`, `arm64-linux-dynamic`, `x64-osx-dynamic` or `arm64-osx-dynamic`; a triplet passed on the command
  line wins. On Windows vcpkg copies the DLLs next to each executable. Elsewhere the root sets
  `CMAKE_INSTALL_RPATH_USE_LINK_PATH` under vcpkg, so the executables in `bin/` find libraries in `vcpkg_installed`.
- `vcpkg.json` pins each library (`overrides`) to the version `External.cmake` fetches. The `vcpkgPins` headless check
  fails when they drift, or when a manifest dependency has no override. FreeType is the one documented exception:
  vcpkg has no 2.14.1, so it pins 2.14.3 against the tag `VER-2-14-1`, and the check accepts exactly that pair. Bump a
  tag and its override together.
- Some pins exist only to keep the old versions buildable. `minizip` is pinned because the assimp 6.0.2 port needs
  the targets of minizip 1.3.1. glm and assimp name a `port-version` because their first port version does not build
  now (a changed glm archive hash, the minizip targets).
- The binary cache is vcpkg's default or `VCPKG_BINARY_SOURCES`. CI clones vcpkg at the baseline, bootstraps it and
  caches that directory.
- vcpkg reads only the top-level manifest. An application that adds the engine must list `glm`, `glfw3`, `assimp` and
  `freetype` in its own `vcpkg.json` to use vcpkg for them. Any it omits are built by `FetchContent` as before.
- `Headers.cmake` copies public headers (`*.h`) into `include/VulkanEngine/` for external (FetchContent) consumers.
  The copies are not self-contained: their rooted includes resolve through the exported `source/` directory, so a
  consumer links the `VulkanEngine` target rather than only adding the copy directory to its include path. A
  consumer header at the same rooted path as an engine one (`utilities/Buffers.h`, say) would be picked instead.
- The library exports `source/` as a PUBLIC include directory. Engine files include each other by paths rooted
  there (`components/pipelines/Pipeline.h`, `utilities/Buffers.h`), never by `../`: MSVC opens the unnormalized
  `dir/../..` path, so a long relative include can pass MAX_PATH (260) in a deep consumer build directory (C1083)
  although the file exists. Same-directory and child-directory includes stay relative. Shader includes are separate.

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
