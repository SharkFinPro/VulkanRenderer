# AGENTS.md

> **Living document, loaded at the start of every agent session.** It holds what every change needs: the
> safeguards, the shape of the engine and where the rest of the knowledge lives. Area rules and design notes live in
> the files the [documentation map](#documentation-map) lists, and [Keeping the docs current](#keeping-the-docs-current)
> says where new knowledge goes. The `agentDocs` headless check holds this file to a size budget.

## Project Overview

- **VulkanRenderer** is a custom real-time 3D (and some 2D) rendering engine written in modern C++ (C++23) on the
  Vulkan API.
- The deliverable is a reusable library, **`VulkanEngine`** (CMake target/project name). All engine code lives in the
  `vke` namespace.
- Vulkan is used via **vulkan-hpp RAII** (`vulkan/vulkan_raii.hpp`), with dynamic dispatch loader and
  `VULKAN_HPP_NO_STRUCT_CONSTRUCTORS`.
- No standalone application ships from the engine. Executables are small **test apps** under `tests/*` that drive the
  library.
- Scope today: rendering experiments and feature validation (lighting/shadows, ray tracing, mouse picking, cubemaps,
  particle systems/smoke, procedural foliage (a sword fern), clouds, fonts, 2D, volume surfaces). It is a
  personal/learning engine, not yet a product runtime.

## AI Agent Guidelines

- **Role:** you are a coding agent working for the VulkanRenderer maintainer, extending the engine described here
  while following its conventions.
- Read this file first. Before changing an area, read its own `AGENTS.md` and the design note the
  [documentation map](#documentation-map) names for it. Claude Code loads a folder's `AGENTS.md` once it reads a
  file in that folder, but a search alone does not load it, so open one file there before planning. A subagent
  loads them the same way, so a brief should name the notes that matter.
- Understand existing patterns (the facade, manager/component split, `PipelineType` keying, RAII ownership,
  forward-declaration style) before introducing new ones. Prefer **extending existing systems over creating
  parallel ones**.
- Do not introduce new frameworks, dependencies, or large architectural rewrites without approval. Add dependencies
  only via `source/cmake/External.cmake`.
- Avoid speculative refactors. Keep changes scoped and incremental.
- When adding engine files, update `Sources.cmake`; when adding a test, update `tests/CMakeLists.txt`.
- Ask questions rather than assuming intent, especially on lifetime/ownership, threading, and long-term direction.

## Repository Structure

| Path | Responsibility |
|------|----------------|
| `CMakeLists.txt` (root) | Top-level config, output dirs (`bin/`), RPATH, copies `tests/assets/`, `enable_testing()`. Builds tests automatically when this is the top-level project. |
| `CMakePresets.json` | Ninja configure presets `vke-debug`, `vke-release`, `vke-profile`, each writing to `cmake-build-<preset>`. |
| `source/` | The `VulkanEngine` library. The only place engine code lives. |
| `source/VulkanEngine.{h,cpp}` | Engine facade: owns all subsystems, exposes accessors, drives the frame. |
| `source/EngineConfig.h` | `EngineConfig` - window/camera/ImGui/rendering/jobs/memory startup configuration. |
| `source/components/` | The engine subsystems, one subdirectory each (see Architecture Overview). |
| `source/components/pipelines/` | Pipeline infrastructure (`Pipeline`, `GraphicsPipeline`, `ComputePipeline`, `RayTracingPipeline`), descriptor sets, uniform buffers, shader modules, `PipelineManager`; concrete pipelines and `PipelineTypes.h` under `implementations/`. |
| `source/components/assets/cache/` | `DerivedDataCache`: mip levels and levels of detail kept on disk. |
| `source/components/assets/residency/` | Which mip levels textures hold, by budget. |
| `source/components/assets/volume/` | Volume surfaces: source, chunk grid, extractor, scheduler, palette, `VolumeSurface`. |
| `source/components/uploadQueue/` | `UploadQueue`: the frame upload queue behind `Mesh` and mip levels. |
| `source/components/profiler/` | `Profiler` and `FrameStatistics`: per-frame CPU and GPU timings and statistics. |
| `source/utilities/` | Low-level, dependency-light helpers (buffers, images, events, culling math, jobs, frame limiter). |
| `source/shaders/` | GLSL shaders, compiled to SPIR-V at build time. |
| `source/assets/` | Engine-bundled assets (noise, cubemap, foliage leaf textures). |
| `source/cmake/` | CMake includes (sources, dependencies, shaders, assets). |
| `docs/architecture/` | Design notes, see the [documentation map](#documentation-map). |
| `tests/` | Test/demo executables and headless checks, one subdirectory per app; shared `common/` and `assets/`. |
| `.github/workflows/` | `cmake-multi-platform.yml` CI. |

## Build System

- **CMake >= 3.27**, C++23, a **shared library**. Configure with a preset (`cmake --preset vke-debug`, then
  `cmake --build cmake-build-vke-debug`); `ctest` in a build directory runs the headless checks.
- Layering: root -> `add_subdirectory(source)` then (conditionally) `add_subdirectory(tests)`.
  `VulkanProject_BUILD_TESTS` defaults OFF, but is forced ON when this repo is the top-level project, so building
  standalone builds the tests and consuming via FetchContent does not.
- Source files are enumerated explicitly in `source/cmake/Sources.cmake` (grouped lists, not globs) with an
  existence-check loop. **Add new engine files there.**
- Shaders are globbed and compiled to `bin/assets/shaders/`, so a new shader needs a reconfigure. Assets are copied
  to `bin/assets/` at configure time and loaded by relative path, so **executables run from `bin/`**.
- The private precompiled header holds only stable third-party and standard headers, never engine headers; still
  include what you use.
- **Dependency direction (must hold):** `tests/*` -> `VulkanEngine`; within the library, `components/*` may use
  `utilities/*`; `utilities/*` depends on nothing engine-specific. Tests never depend on each other; engine never
  depends on tests.
- Detail (presets and `VKE_PROFILE`, dependencies and vcpkg, shader flags, header copies, the precompiled header):
  [build.md](docs/architecture/build.md).

## Architecture Overview

- **Engine facade.** `VulkanEngine` owns and wires the subsystems (all `shared_ptr`), exposes a subset via getters
  (`getAssetManager`, `getCamera`, `getGpuCapabilities`, `getImGuiInstance`, `getLightingManager`,
  `getRenderingManager`, `getWindow`), and runs the loop via `isActive()` / `render()`. It also owns one `JobPool` (`EngineConfig::Jobs::workerCount`),
  created before the other subsystems and destroyed before anything else, including the device; internal for now,
  with no getter but the engine side `AssetManager::getJobPool`, whose result nothing keeps. It owns the `UploadQueue`
  too, created before `AssetManager`. Its destructor shuts every subsystem
  down and destroys the device even when the application still holds what a getter or `AssetManager` returned; those
  are inert afterwards: calls that need the GPU throw and descriptor or GPU-resource getters must not be called
  (`DeviceObject`, see [resources.md](docs/architecture/resources.md)).
- **Core / device layer.** `Instance` (+ `DebugMessenger`), `Surface`, `Window` (GLFW), `PhysicalDevice`,
  `LogicalDevice`. `PhysicalDevice` picks the best GPU that meets every requirement (ray tracing is optional) and
  reports it as `GpuCapabilities`. `LogicalDevice` owns the deferred destruction queue (resources the GPU may still use are retired,
  never destroyed in place, so destroying one never idles the device) and pooled device memory.
- **Rendering.** `RenderingManager` renders the application's `View`s (created and destroyed at runtime; the engine
  creates none) offscreen, in ImGui windows, the app's or the main one, plus the swapchain pass, and delegates to
  `Renderer3D` and `Renderer2D`. Every pass reads objects from one per-frame scene set and draws sorted, culled,
  instanced runs; a view lights its objects and volume surfaces deferred unless set to forward, and optional ray
  tracing composites into the same pass. `FrameScheduler` owns all frame synchronization (one timeline semaphore).
- **Pipelines.** `PipelineManager` builds and owns pipelines keyed by the `PipelineType` enum, the central key tying
  render requests to pipelines, with one shared descriptor set numbering.
- **Resources.** `AssetManager` loads and owns textures, models, render objects, materials, fonts, smoke systems,
  clouds, rigged models and volume surfaces; `Mesh` is the non-blocking upload path through the `UploadQueue`.
- **Foliage.** Procedural plants (`Swordfern`) generated on the GPU from one shared shape function: strips in raster,
  and per-frame triangles in a rebuilt BLAS, alpha cut out by an any hit shader, when ray tracing.
- **Volume surfaces.** A signed distance field the application owns (`VolumeSource`), meshed per chunk on `JobPool`
  workers and drawn, shadowed, picked, outlined and traced like a model.
- **Lighting.** `LightingManager` owns point, spot and directional lights with ranges, every submitted one lit,
  shadow maps lent from a bounded pool (cascaded for directional lights), one world-space shadow bias scheme and PCF
  filtering, matching between raster and ray tracing.
- **Compute.** `ComputingManager` handles compute-pipeline dispatch (e.g. particle/smoke systems).
- **Profiling.** `Profiler` (from `RenderingManager::getProfiler`) times each frame's CPU stages and GPU passes as
  nested spans and reports them with draw, resource and memory counts in `FrameStatistics`, once the GPU finishes it.
- **Window.** `Window` wraps GLFW; with the custom decoration the application draws its own title bar and
  native backends (`components/window/chrome/`, one per window system) keep moving, resizing and snapping native.
- **UI.** `ImGuiInstance` integrates Dear ImGui (docking) with a configurable dockspace, the views' windows and
  detachable OS windows (multi-viewport).
- **Utilities.** `EventSystem`, `Buffers`, `Images`, `Bounds`/`Frustum`, `FrameLimiter`, `JobPool` and
  `CompletionQueue`, a job's only route to the GPU but view recording.

## Documentation map

Each design note is the single home for its topic. A folder's `AGENTS.md` loads with the first file read there.

| Topic | Read before you change | Note |
|-------|------------------------|------|
| Rendering | views, post chain, fog, the scene set, draw lists, culling, levels of detail, G-buffer, deferred shading, ray tracing, outlines, debug lines, frame sync | [rendering.md](docs/architecture/rendering.md) |
| Mouse picking | `MousePicker`, pick modes and requests, `PickResult` | [mouse-picking.md](docs/architecture/mouse-picking.md) |
| Frame pacing | present modes, the frame rate cap | [frame-pacing.md](docs/architecture/frame-pacing.md) |
| Profiling | `Profiler`, CPU and GPU spans, `FrameStatistics`, command and resource counts | [profiling.md](docs/architecture/profiling.md) |
| Lighting and shadows | lights, ranges, light tiles, shadow maps, cascades, bias, filtering | [lighting-and-shadows.md](docs/architecture/lighting-and-shadows.md) |
| Volume surfaces | sources, chunking, extraction, scheduling, palettes, traced chunks | [volume-surfaces.md](docs/architecture/volume-surfaces.md) |
| Foliage | foliage kinds, their pipelines and generators, the foliage BLAS and hit shaders, adding a kind | [foliage.md](docs/architecture/foliage.md) |
| Resources | assets, materials, mip levels, making levels of detail, release, the disk cache, descriptor allocation, `Mesh`, uploads, device memory | [resources.md](docs/architecture/resources.md) |
| ImGui and windows | the dockspace, detached windows, DPI, window input, fullscreen, close requests, the swapchain format | [imgui-and-windows.md](docs/architecture/imgui-and-windows.md) |
| Custom title bars | the custom decoration, title bar layouts, the native backends per window system | [custom-title-bars.md](docs/architecture/custom-title-bars.md) |
| Build | presets, dependencies, the CI compiler cache, shader compilation, assets, header copies, the precompiled header | [build.md](docs/architecture/build.md) |

Folder rules:
[renderingManager](source/components/renderingManager/AGENTS.md), [pipelines](source/components/pipelines/AGENTS.md),
[lighting](source/components/lighting/AGENTS.md), [assets](source/components/assets/AGENTS.md),
[assets/volume](source/components/assets/volume/AGENTS.md), [uploadQueue](source/components/uploadQueue/AGENTS.md),
[logicalDevice](source/components/logicalDevice/AGENTS.md), [physicalDevice](source/components/physicalDevice/AGENTS.md),
[window](source/components/window/AGENTS.md), [imGui](source/components/imGui/AGENTS.md),
[utilities](source/utilities/AGENTS.md), [shaders](source/shaders/AGENTS.md), [cmake](source/cmake/AGENTS.md),
[tests](tests/AGENTS.md).

## Development Principles

- **Namespace:** everything engine-side is in `vke`. Keep it that way.
- **Includes:** engine files include each other by paths rooted at `source/` (`components/...`, `utilities/...`),
  never `../`; same-directory and child-directory includes stay relative.
- **Headers:** include guards are `#ifndef VKE_<NAME>_H` (newer files); some older files still use `VULKANPROJECT_*`;
  prefer `VKE_*` for new files. Forward-declare engine types in headers and include in `.cpp` to keep build coupling
  low.
- **Naming:** `PascalCase` types, `camelCase` methods/locals, `m_` member prefix, `PascalCase.cpp/.h` files matching
  the class. Enum values are `camelCase`.
- **Ownership:** subsystems are shared via `std::shared_ptr`; non-owning collaborators are passed by
  `const std::shared_ptr<T>&`. RAII (vulkan-hpp `vk::raii::*`) owns all Vulkan handles; avoid manual destroy.
- **No heap allocation on per-draw/per-frame paths:** take `vk::ArrayProxy<const T>` (not `const std::vector<T>&`) for
  Vulkan arrays, so `{ x }` and single values don't build a vector; use `constexpr`/`std::array`/reused member scratch
  rather than local vectors; take templates (as `DescriptorSet::updateDescriptorSets` does) rather than
  `std::function` for callbacks run each frame. `parallelRanges` above its grain is the exception.
- **Null arguments:** a pointer the application passes to the public API is checked on entry with `requireArgument`
  (`utilities/RequireArgument.h`), which throws `std::invalid_argument`, unless the header says what null means.
- **`[[nodiscard]]`** on getters/queries is standard. Prefer `const` accessors.
- **Separation:** one class per subsystem directory; managers coordinate, components do the work.
- **Testable seams:** pure math and scheduling logic lives in engine-independent sources with a headless check, and
  a C++ mirror of shader math changes with its shader.

## Test Applications

- Each subdirectory under `tests/` is one executable linking `VulkanEngine`, registered in the `TESTS` list in
  `tests/CMakeLists.txt`: focused feature tests, integration tests and benchmarks. Tests consume the public engine
  API only.
- Headless checks need no GPU, compile the sources they check instead of linking the engine, and run under CTest
  (and so in CI).
- The catalog, each app's flags and the rules for adding one: [tests/AGENTS.md](tests/AGENTS.md).

## Keeping the docs current

Update documentation in the same change as the behavior it describes. Put each fact in one place:

- **A project-wide safeguard or convention** goes here. Keep this file within its budget; move detail out rather
  than growing it.
- **A rule that matters only when editing one folder** goes in that folder's `AGENTS.md`, linked from the folder
  list above. Add one when a new folder has rules a change could break.
- **Design that spans folders** goes in `docs/architecture/<topic>.md`, with a row in the documentation map.
- Link to the home of a fact rather than restating it, and point at code, a test or a build-enforced table where one
  already says it. Wrap prose (not table rows) at about 120 columns so concurrent edits merge.
- Describe the code as it is now, with no history narration, and delete what stops being true.
