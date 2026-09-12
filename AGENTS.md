# AGENTS.md

> **Living document.** Keep this current. When architecture, conventions, workflows, dependencies, or
> repository structure change, update this file in the same change. Keep it concise (target 2–5 pages) —
> summarize systems and link to code; don't duplicate what file names, CMake, or source already make obvious.
> Read this before making changes.
>
> **Scope: the engine.** This file covers `source/` — the `VulkanEngine` library. Two subtrees have their
> own AGENTS.md and this one does not duplicate them:
>
> | File | Covers |
> |------|--------|
> | [`tools/AGENTS.md`](tools/AGENTS.md) | The humanoid asset pipeline — generator, weld, anatomy. Authoring, not runtime. |
> | [`tests/human/AGENTS.md`](tests/human/AGENTS.md) | The `human` test app: pose GUI, animation clips, limb collision, capture flags. |

## Project Overview

- **VulkanRenderer** is a custom real-time 3D (and some 2D) rendering engine written in modern C++ (C++23) on the Vulkan API.
- The deliverable is a reusable library, **`VulkanEngine`** (CMake target/project name). All engine code lives in the `vke` namespace.
- Vulkan is used via **vulkan-hpp RAII** (`vulkan/vulkan_raii.hpp`), with dynamic dispatch loader and `VULKAN_HPP_NO_STRUCT_CONSTRUCTORS`.
- No standalone application ships from the engine. Executables are small **test apps** under `tests/*` that drive the library.
- Scope today: rendering experiments and feature validation (lighting/shadows, ray tracing, mouse picking, cubemaps, particle systems/smoke, procedural plants, clouds, fonts, 2D, skinned characters). It is a personal/learning engine, not yet a product runtime.

## Repository Structure

| Path | Responsibility |
|------|----------------|
| `CMakeLists.txt` (root) | Top-level config, output dirs (`bin/`), RPATH, copies `tests/assets/`. Builds tests automatically when this is the top-level project. |
| `source/` | The `VulkanEngine` library. The only place engine code lives. |
| `source/VulkanEngine.{h,cpp}` | Engine facade: owns all subsystems, exposes accessors, drives the frame. |
| `source/EngineConfig.h` | `EngineConfig` struct — window/camera/ImGui/rendering startup configuration (e.g. initial ray tracing state). |
| `source/components/` | The engine subsystems (see Architecture). Each subsystem is its own subdirectory. |
| `source/components/pipelines/` | Pipeline infrastructure (`Pipeline`, `GraphicsPipeline`, `ComputePipeline`, `RayTracingPipeline`), descriptor sets, uniform buffers, shader modules, `PipelineManager`. |
| `source/components/pipelines/implementations/` | Concrete pipelines + shared `PipelineTypes.h` (the `PipelineType` enum) and vertex input definitions. |
| `source/utilities/` | Low-level, dependency-light helpers: `Buffers`, `Images`, `EventSystem`, `Screenshot`. |
| `source/shaders/` | GLSL shaders, compiled to SPIR-V at build time (see Build System). |
| `source/assets/` | Engine-bundled assets (noise, cubemap, bendy data). |
| `source/cmake/` | Modular CMake includes (Sources, Dependencies, External, CompileShaders, Assets, Headers). |
| `tests/` | Test/demo executables, one subdirectory per app. `tests/common/` shared GUI helpers, `tests/assets/` runtime assets. |
| `tools/` | Standalone authoring scripts for the humanoid asset, not part of any build and not required to build or run anything — see `tools/AGENTS.md`. |
| `.github/workflows/` | `cmake-multi-platform.yml` CI. |

## Build System

- **CMake ≥ 3.27**, C++23. Built as a **shared library** (`BUILD_SHARED_LIBS ON`); on MSVC, `WINDOWS_EXPORT_ALL_SYMBOLS`.
- Layering: root → `add_subdirectory(source)` then (conditionally) `add_subdirectory(tests)`.
- `VulkanProject_BUILD_TESTS` defaults OFF, but is forced ON when this repo is the top-level project. So building standalone builds the tests; consuming via FetchContent does not.
- Source files are enumerated explicitly in `source/cmake/Sources.cmake` (grouped lists, not globs) with an existence-check validation loop. **Add new engine files there.**
- Dependencies are fetched with `FetchContent` in `source/cmake/External.cmake`: GLFW 3.4, GLM 1.0.1, Assimp 6.0.2, stb (master), ImGui (docking), FreeType 2.14.1. Vulkan is `find_package`d. `imgui` is compiled as a local static target with the GLFW+Vulkan backends.
- Shaders: `CompileShaders.cmake` globs `source/shaders/**` and compiles each to `bin/assets/shaders/...spv` via `glslangValidator --target-env vulkan1.3` (include dir `shaders/include`); `shaders/common/*.glsl` are include-only and are globbed as build dependencies rather than compiled. The `Shaders` target is a build dependency of `VulkanEngine`. `*.spv` is git-ignored. **Both globs run at configure time, so a new shader file needs a CMake reconfigure** — without one it is never compiled and the runtime reports "failed to open file!".
- Assets are copied to `bin/assets/` at configure time (`Assets.cmake`, plus root copying `tests/assets/`). Runtime asset paths are relative (e.g. `assets/textures/white.png`), so executables must run from `bin/`.
- `Headers.cmake` copies public headers into `include/VulkanEngine/` for external (FetchContent) consumers.
- **Dependency direction (must hold):** `tests/*` → `VulkanEngine`; within the library, `components/*` may use `utilities/*`; `utilities/*` depends on nothing engine-specific. Tests never depend on each other; engine never depends on tests.

## Architecture Overview

**Engine facade** — `VulkanEngine` owns and wires the subsystems (all `shared_ptr`), exposes a subset via getters (`getAssetManager`, `getCamera`, `getImGuiInstance`, `getLightingManager`, `getRenderingManager`, `getWindow`), and runs the loop via `isActive()` / `render()`.

**Core / device layer** — `Instance` (+ `DebugMessenger`), `Surface`, `Window` (GLFW), `PhysicalDevice`, `LogicalDevice`. These form the Vulkan context the rest of the engine builds on.

**Rendering** — `RenderingManager` orchestrates per-frame work: an offscreen pass rendered into a `RenderTarget`/`ImageResource`, presented into an ImGui "Scene View" dock, plus the swapchain pass. It delegates to `Renderer3D` (render objects grouped by `PipelineType`, shadow maps, mouse picking, grid, lines, smoke, plants, clouds, optional ray tracing) and `Renderer2D`. `SwapChain` and `CommandBuffer`/`SingleUseCommandBuffer` support it. `FrameScheduler` (owned by `RenderingManager`, also used by `ComputingManager` and the engine loop) owns all frame synchronization: one timeline semaphore paces the CPU and orders the per-frame compute → offscreen → swapchain submissions; binary semaphores are used only for WSI acquire/present. Barriers use Synchronization2 (`vk::ImageMemoryBarrier2` via `CommandBuffer::pipelineBarrier`).

**Pipelines** — `PipelineManager` builds and owns pipelines keyed by the `PipelineType` enum (`PipelineTypes.h`), and exposes bind/push-constant/descriptor helpers. Concrete pipelines live in `pipelines/implementations/`. Push-constant payloads are modeled as a `std::variant` per pipeline type in `Renderer3D`.

**Resources / assets** — `AssetManager` loads and owns textures (`Texture2D/3D/Cubemap/Glyph`), models (`Model`, via Assimp), `RenderObject`s, fonts (`Font`), smoke systems, and clouds; it manages descriptor set layouts and a pooled descriptor allocator.

**Compute** — `ComputingManager` handles compute-pipeline dispatch (e.g. particle/smoke systems).

**UI** — `ImGuiInstance` integrates Dear ImGui (docking) with a configurable dockspace and scene-view window.

**Utilities** — header-only templated `EventSystem` (typed listener tuples; e.g. `FramebufferResizeEvent`); `Buffers`, `Images`, `Screenshot`.

### Models and meshes

A `Model` is a **list of `Mesh` submeshes plus a material table**, not a single buffer pair. `Mesh` owns one vertex/index buffer pair and its own BLAS; `MaterialDesc` holds texture paths resolved against the model's directory. Loading walks the `aiNode` hierarchy and bakes each node's transform into its vertices — `aiProcess_PreTransformVertices` is deliberately *not* used, since it collapses submeshes and destroys the hierarchy skinning needs. `RenderObject` holds one descriptor set per submesh (shared transform, per-material textures); textures named by a material win, and the ones passed to `loadRenderObject` are the fallback when a material declares none.

Two invariants worth knowing: `Renderer3D` rebinds the descriptor set per submesh, and `RayTracer::populateInstanceArray` and `updateRTSceneInfo` must walk submeshes in the same order, because `instanceCustomIndex` is the index into the `MeshInfo` table.

### The vertex layout, and the two ways to break it

`Vertex` is 96 bytes and is mirrored by the GLSL struct in **`shaders/common/VertexData.glsl`**, which the ray tracing hit shader and all three skinning compute passes include. That is the single declaration of the layout; `Vertex.h` `static_assert`s every offset, because a mismatch produces shredded geometry rather than a validation error. Ray tracing is the engine default (`EngineConfig::Rendering::rayTracingEnabled`), so a test that opts out will not catch it — check at least one ray-traced test after touching the vertex layout.

`MeshInfo` (`RayTracer.h`) is mirrored by hand in `object.rchit` under scalar block layout and carries the **full material set** — base colour, normal, ORM, the skin lookup index and the glTF scalar factors. **Change one and you must change the other**; a mismatch produces garbage texture indices and takes the GPU down with no validation error.

Two further traps, both of which fail silently:

- `UniformBuffer::update` memcpys the buffer's **full allocated size** from the caller's pointer, so a buffer must never be larger than the data handed to it — that mismatch is a heap overread, not a truncated copy.
- **Never pass a `nonuniformEXT` bindless array element into a function as a `sampler2D`.** The qualifier does not reliably survive the call, and the failure mode is a silent GPU crash. `pbrDirectSkin` takes the already-sampled lookup value and `skinLutCoord` computes the coordinate, so the fetch always stays at the call site.

## Shading

**PBR** — `PipelineType::pbrObject` / `skinnedPbrObject` run Cook-Torrance metallic-roughness (`shaders/common/PBR.glsl`, `Pbr.frag`) with tangent-space normal mapping. They sit *alongside* the Phong `object` pipeline rather than replacing it, so existing tests are untouched. `Vertex` carries a tangent (xyz + handedness `w`; the bitangent is reconstructed in the shader). Object-set bindings: **2** normal map, **3** metallic-roughness, **6** material factors, **7** the shared skin LUT. Materials with no such map fall back to neutral defaults the engine computes for itself (`components/assets/textures/GeneratedTextures.h`) so the shaders sample unconditionally.

Textures upload as UNORM, so `Pbr.frag` decodes base colour with `toLinear`, lights in linear space, then applies ACES tonemapping and `toSrgb` — the colour target is 8-bit, so tonemapping is what keeps highlights from clipping. The ray tracing hit shader runs the same PBR path; hit and miss shaders return **linear** radiance and `object.rgen` tonemaps once at the end, because doing it per hit would compress a reflection twice.

**Lighting intensities are not interchangeable between the two pipelines**: PBR's diffuse divides by pi, so Phong-tuned values come out roughly 3x too dark — and PBR-tuned values fed to a Phong shader blow out to white.

**Subsurface scattering** — Skin uses Penner's pre-integrated scattering rather than a screen-space blur. `GeneratedTextures::skinLut()` integrates the d'Eon six-Gaussian diffusion profile into a 64×64 lookup on first use: **U is N·L remapped to 0..1, V is curvature**. `Pbr.frag` derives curvature from screen-space derivatives (`fwidth(N) / fwidth(fragPos)`), so nothing needs baking per vertex, at the cost of some silhouette noise. The lookup **already includes the N·L falloff**, so unlike the Lambert branch it must not be multiplied by N·L again. `MAX_SKIN_CURVATURE` in `PBR.glsl` must match `MAX_CURVATURE` in `GeneratedTextures.cpp`. Ray tracing stages have no screen-space derivatives, so `RT_SKIN_CURVATURE` is a fixed mid-range stand-in. Enable it per material via `RenderObject::setSubsurfaceStrength(materialName, strength)`, which matches on the glTF material name so callers never depend on submesh ordering.

The effect only shows around the terminator, so **an evenly lit figure hides it entirely** — a scene wanting to show it needs a dominant key light.

**Ambient occlusion & indirect light** — AO is **baked per vertex** into the model's `COLOR_0` channel (a standard glTF attribute, so it survives Assimp with no custom extension) and lands in `Vertex::occlusion`. `hemisphericAmbient` in `PBR.glsl` shapes ambient by surface direction; the two are multiplied into each light's ambient term, which is why a shaped, occluded ambient can carry far higher per-light `ambient` values than a flat constant could.

**Image-based lighting** — Ambient comes from the environment, projected into **nine spherical harmonic coefficients** in `shaders/common/Sky.glsl`. SH rather than a convolved cubemap for two reasons: irradiance is a cosine convolution whose kernel has almost no energy above the second band, so nine `vec3`s reconstruct it to within a couple of percent; and the same constants work in the rasterised *and* ray traced paths, where a cubemap would need a separate binding because a bindless `sampler2D[]` cannot hold one.

**`Sky.glsl` holds the gradient, its SH projection and `SKY_RADIANCE_NORMALISATION` together, and all three are one unit** — change a colour or the falloff exponent and the other two are stale. They are in one file precisely because they were once split between a shader and a Python script that carried its own copy of the gradient, which is a silent way to project a sky nobody draws. Both re-derivations are written out at the point of use.

`iblAmbient` adds a specular term along the reflection vector using `envBRDFApprox`, Karis' analytic fit to the split-sum BRDF. Split-sum wants *prefiltered radiance*, and nine SH bands are the fully-blurred end of that chain — right for a rough surface, wrong for a smooth one. There is no mip chain; instead both ends are evaluated exactly and interpolated by roughness, since the sky is analytic. `skyRadiance` in `PBR.glsl` is the sharp end and is the single evaluation of the gradient — `sky.rmiss` calls it too, so what a surface reflects and what is drawn behind it cannot drift apart.

**Soft shadows** — `shaders/common/Shadows.glsl` holds the sample pattern shared by both paths, and only the pattern: the comparisons stay at the call site because the shadow maps are bindless arrays indexed with `nonuniformEXT`. The rasterised path (`Pbr.frag`) does percentage-closer filtering over a Vogel disc — 16 taps, world-space for cube maps and texel-space for the projective spot maps, since a texel of a projective map covers more ground the further down the cone it lands. Its penumbra is a fixed width at the receiver. Bias is a **normal offset**, not a depth constant (`shadowNormalOffset`): a filter of radius r reads a patch r across, so on a tilted surface the far half of the patch reports itself shadowed, and a depth bias large enough to cover that detaches every shadow from its caster. The ray traced path (`object.rchit::lightVisibility`) instead spreads `SHADOW_RAY_SAMPLES` rays over a disc of radius `SHADOW_LIGHT_RADIUS` at the light, so the penumbra widens with occluder-to-receiver distance on its own — the one thing a filter width cannot express. **`shadowDiscOffset` takes the tap count as an argument** because the two paths take different numbers (16 against 8); passing the wrong one crowds every tap toward the centre, which quietly narrows the penumbra rather than failing.

## Skinning and deformation

**Skeleton** (`assets/objects/Skeleton.{h,cpp}`) holds a flat bone list ordered so a parent always precedes its children, letting `computePalette` resolve local pose → global → palette in one forward pass. `Model::loadSkeleton` builds it by collecting bone names off `aiMesh::mBones` and then walking the node tree; nodes between bones are folded into the child's `restLocal` rather than taking palette slots. Skinned meshes deliberately skip the node-transform bake (their bone offset matrices already expect mesh space). `Vertex` carries `boneIds`/`boneWeights`; zero total weight means "unskinned" and the shaders fall back to bind pose instead of collapsing to the origin.

`RenderObject` owns the per-instance pose (`setJointRotation` / `setJointRotationEuler`) and rebuilds the dual-quaternion palette only when a joint actually moves. **The palette reaches the GPU through `SkinnedGeometry`'s compute sets alone** — the object descriptor set has no palette binding, because since posing moved to compute no raster shader reads one. Skinned drawing needs `PipelineType::skinnedObject`, and shadow passes pick `skinnedShadow` / `skinnedPointLightShadowMap` **per object**, since a posed character must cast a posed shadow — not to skin, but because they must draw from the posed buffer.

**The blend is dual quaternion skinning** (`shaders/common/Skinning.glsl`, included by `SkinVertices.comp` and `DeltaMush.comp` — the only two consumers, each naming its own palette set and binding; the header has no default slot and refuses to compile without one). `computePalette` produces matrices; `Skeleton::toDualQuaternion` converts them once per frame on the CPU and the palette reaches the GPU as `DualQuaternion` — real, dual and `params`, a **48-byte stride, not 64**. Linear blend skinning averages matrices, which drags a blended vertex toward the chord between its bone poses and deflates bent joints; blending rigid transforms and renormalising avoids that. Two constraints follow: the palette **must stay rigid** (rotation + translation, no scale — true for any pose built from joint rotations, but a bind pose with baked scale would lose it), and bones are flipped into a common hemisphere before blending because `q` and `-q` are the same rotation and mixing signs folds the joint inside out.

**The skinning path assumes bind-pose bone locals are pure translations.** `Skeleton::computeFlex` measures a joint's deviation from bind as the rotation sitting in its local pose, and `RenderObject::setJointRotation` replaces that rotation outright while keeping only the bind translation. Both are correct exactly when `Bone::restLocal` has no rotational part — true for the generated humanoid (all 54 joint nodes are translation-only) and **false for most DCC-exported rigs**, where a bone's local transform carries its orientation. On such a rig the flex term would be non-zero at rest, which breaks Delta Mush's "bind pose is exactly the identity" property, and posing would snap bones off their bind orientation. Nothing checks this today; it is the first thing to fix before loading a second skeleton.

**Muscle bulge and skin creases** — `COLOR_0.g` carries a **signed pose response** baked per vertex: positive on a muscle belly, negative inside a crease. One signed channel covers both because no vertex is ever both, which is what let it fit in `Vertex`'s old padding. At runtime `Skeleton::computeFlex` measures how far each bone has rotated from bind, ships it in the palette entry's `params.x`, and `applyFlex` in `Skinning.glsl` displaces along the *posed* normal. Rigid skinning cannot do this on its own: it moves the surface with the bones and nothing else, so a bent elbow keeps exactly the silhouette it had straight.

### The posed geometry pipeline

Rays intersect an acceleration structure built from a vertex buffer; neither is anything a vertex shader's skinning ever reaches. **`SkinnedGeometry`** (`assets/objects/SkinnedGeometry.{h,cpp}`) resolves that by posing the geometry itself, in compute, into a buffer **both render paths read**. Three passes run per frame, in this order and for the reasons given:

```
SkinVertices.comp  →  DeltaMush.comp  →  SmoothNormals.comp
```

- It belongs to a **`RenderObject`, not a `Model`** — the pose does. Two objects can share a `Model` and stand in different poses, and a per-`Mesh` structure could only hold the last pose written to it. `RenderObject::getBLAS(i)` / `getVertexBuffer(i)` hand out posed data for a skinned object and the mesh's own build-once data otherwise, so `RayTracer` never branches on it.
- The **merged vertex buffer must carry the posed vertices too**, not just the acceleration structure. `object.rchit` reads normals, tangents and UVs out of that buffer, so a bind-pose copy there lights a correctly posed silhouette with the wrong surface.
- **Do not reintroduce a second implementation of the skinning maths.** `Skinning.glsl` is included by both the raster vertex shaders and the compute pass so there is exactly one. A CPU mirror existed and was removed: two implementations of one idea diverge eventually, and the failure renders a figure whose shading and silhouette disagree rather than erroring.
- The bind-pose case is the cheap regression test: with no pose applied the palette is identity and every stage is the identity, so a capture must come back pixel-identical.

**Where the work is recorded.** `SkinnedGeometry::update` takes a `CommandBuffer` and only records into it — the raster path passes the offscreen command buffer, so posing costs no submission of its own. The ray tracing path is the exception: `RayTracer` builds its acceleration structures on separate submissions taken *during* that same recording, and those read the posed buffer, so `Renderer3D::updateSkinnedGeometry` gives the pose its own submission when ray tracing is on (`posedGeometryNeededImmediately`). The palette is one host-visible buffer rather than one per frame in flight, which is safe only because `RenderingManager` waits on the offscreen submission every frame.

**Delta Mush — skin that folds and stretches as one sheet.** Rigid skinning moves each vertex by its own blended transform and by nothing else, so neighbouring vertices whose weights differ pull apart at different rates — the collapsed inside and flattened outside of a bent joint. Every frame the posed positions get `DeltaMushPipeline` iterations of uniform Laplacian smoothing, a strong low-pass filter that distributes a joint's deformation across the skin spanning it; then the shape is restored as a per-vertex offset recorded once at bind pose against the same smoothed surface.

Six things about it are load-bearing:

- **At bind pose it is exactly the identity.** Bake and apply build the frame with the same code from the same buffer, so an unposed figure reproduces its own vertices to float round-off. That is the regression test.
- It runs **between** `SkinningPipeline` and `SmoothNormalsPipeline`. It filters the positions skinning wrote, and the normals pass measures its rotation against the positions Delta Mush leaves behind; recomputing normals first would describe a surface about to move.
- The offset is stored in **world space and transported by a rotation**, not resolved into a tangent frame. A tangent has no canonical direction on a closed surface, so any rule for picking one is arbitrary per vertex — and an arbitrary *but fixed* basis cancels under a pure rotation while **not** cancelling under stretch. Neighbouring vertices that picked different tangents reconstruct along different directions, which is high-frequency ripple in the geometry itself.
- That rotation is **rigid first, shortest arc second**. `rotateBetween(bindSmoothNormal, posedSmoothNormal, delta)` alone is canonical, but a shortest arc between two normals cannot see rotation *about* those normals and silently drops every degree of twist the limb underwent — which tears the surface through itself where the offset is large and neighbours absorb different amounts. So the offset rides `blendSkin`'s own rotation first (the palette is bound to this pass for exactly that), and the shortest arc only corrects what is left onto the smoothed surface. Bind pose is still exact: the palette is the identity there, so the rigid step is too.
- Bake and apply live in **one shader** behind a `mode` push constant, so they cannot disagree about what the offset is measured against.
- The smoothing **ping-pongs between two buffers**. `DeltaMushPipeline` rejects an odd iteration count, because that leaves the result in the wrong buffer for the bake and apply stages to read.

**`DeltaMushPipeline`'s iteration count is a constructor parameter** (`DEFAULT_ITERATIONS`, 30). It counts **passes, so its reach is in vertices, not metres** — about sqrt(n) rings, meaning the physical distance it covers is set by the model's tessellation. A model sampled much more coarsely or finely than roughly 10 mm wants a different number.

It needs a mesh whose surfaces share topology. A Laplacian is defined over neighbours, and disjoint shells that share no topology have none across their seams.

**Welded adjacency.** A mesh gives one point on a surface several vertices wherever an attribute is discontinuous — a texture seam most often. `buildWeldedIndices` maps every vertex to the point it *is*, and both compute passes index their adjacency through that table, so the copies move together for the same reason they render apart. Without it a Laplacian sees one-sided surfaces meeting at nothing and smooths them apart — a real tear, not a texture one.

**Skinned normals.** Rotating the bind normal by the vertex's own blended transform is only correct where the surface moves *rigidly*. Across a joint the blend varies from vertex to vertex, so the surface genuinely compresses on the inside of a bend and stretches on the outside, and a rigidly-rotated normal describes none of it — which reads as skin caving inward at bent joints. `SmoothNormals.comp` carries the normal through **the rotation the surface actually underwent**, measured between area-weighted face normals at bind and in pose. Taking the *difference* of the two, rather than adopting the posed face normals, is what preserves the smoothing the asset authored and keeps the bind pose bit-identical. It transports the **bind** normal, not the one `skinVertex` already rotated — starting from the skinned normal applies the rigid part twice.

Accumulation is a gather over a precomputed adjacency table rather than atomics: float atomics accumulate in nondeterministic order, and two render paths reading one buffer can only be identical if that buffer is bit-reproducible.

**Skin weights must be continuous across a joint.** Wherever two surfaces overlap — a limb sweep and the hand it disappears into, the neck and the jaw — a disagreement about weights moves them at different rates under a pose and the hand visibly slides off its own wrist. That is a property of the asset; see `tools/AGENTS.md`.

## Ray tracing

`RayTracer` rebuilds the TLAS from `getModelMatrix()` every frame, so a `RenderObject`'s position/rotation/scale reach ray tracing through the instance matrix while the pose reaches it through the BLAS and the merged vertex buffer. **When something ray traces in the wrong place, work out which of the two it is before touching either** — "the model does not move under ray tracing" reads like a stale TLAS and is more often a bind-pose BLAS. The transform half has been checked empirically against the raster path (position, rotation, scale, multiple objects, enabling ray tracing mid-run) and agrees to within a pixel with no frame of lag.

Three details that make it safe and are easy to break: `glm::transpose(model)` memcpy'd into `vk::TransformMatrixKHR` is the correct conversion (glm is column-major, the 3x4 target is row-major, and only the first 48 bytes are copied); `m_tlasInfo.pAccelerationStructures = &*m_tlas` stays valid across the rebuild because vulkan-hpp's RAII `operator*` returns a reference into the stable member; and destroying `m_tlas` each frame is safe only because `RenderingManager` calls `FrameScheduler::waitForOffscreenWork()` before the next frame records, so no in-flight frame is still reading it.

A skinned object's BLAS sets `eAllowUpdate` on the initial build and refits (`eUpdate`) every frame after, which is much cheaper than rebuilding and is right for a pose that changes smoothly. Because the topology is only ever fitted at bind pose, an extreme pose degrades traversal quality but not correctness.

**Known rough edge:** `RayTracer` destroys and recreates its TLAS, instance, merged vertex/index and mesh-info buffers every frame, and drives them through several `SingleUseCommandBuffer` submissions that each end in `queue.waitIdle()`. It is correct but it serializes the frame. Reworking it into the `FrameScheduler`'s submissions needs per-frame-in-flight buffer sets and has not been done.

## Screenshots / visual verification

`VulkanEngine::saveScreenshot(path)` reads the offscreen colour target back through a staging buffer and writes a PNG (`utilities/Screenshot.{h,cpp}`, stb_image_write). It idles the device, so it is a verification tool, not a per-frame facility.

Use this rather than screen-scraping the window: the OS reports a console-subsystem app's console as its main window, the grab captures whatever is in front regardless of focus, and neither works headless. The image comes back clean, with no window chrome or ImGui panels, since it is the offscreen target rather than the swapchain. It picks the ray tracing image or the resolve image to match whatever the scene view is showing, and restores the source layout afterwards.

The `human` test wires this to a set of environment variables for scripted capture — see `tests/human/AGENTS.md`.

## Development Principles

- **Namespace:** everything engine-side is in `vke`. Keep it that way.
- **Headers:** include guards are `#ifndef VKE_<NAME>_H` (newer files) — some older files still use `VULKANPROJECT_*`; prefer `VKE_*` for new files. Forward-declare engine types in headers and include in `.cpp` to keep build coupling low (widely used here).
- **Naming:** `PascalCase` types, `camelCase` methods/locals, `m_` member prefix, `PascalCase.cpp/.h` files matching the class. Enum values are `camelCase`.
- **Ownership:** subsystems are shared via `std::shared_ptr`; non-owning collaborators are passed by `const std::shared_ptr<T>&`. RAII (vulkan-hpp `vk::raii::*`) owns all Vulkan handles — avoid manual destroy.
- **`[[nodiscard]]`** on getters/queries is standard. Prefer `const` accessors.
- **Separation:** one class per subsystem directory; managers coordinate, components do the work. The `PipelineType` enum is the central key tying render requests to pipelines.
- **Source list discipline:** every new engine source/header must be registered in `Sources.cmake`.
- **Comments carry invariants, not history.** A comment earns its place when it records something a future edit would silently break — a binding that must match a shader, a count that must stay even, a qualifier that must not cross a function boundary. Design rationale belongs in this file; what a change replaced and what it measured belongs in the commit message. The surrounding shaders and headers are largely comment-free by design.
- **No asset-specific tuning in the engine.** Constants tuned against one model belong behind a parameter with a documented default, not baked into a pipeline.

## Test Applications

- Each subdirectory under `tests/` is one executable: a `CMakeLists.txt` (`project(name)` + `add_executable` linking `VulkanEngine`) and a `main.cpp`. Register new apps in `tests/CMakeLists.txt` (both `add_subdirectory` and the `build_all` target).
- **Focused feature tests** validate one system (`mousePicking`, `cubeMap`, `shadows`, `2D`, `crosses`, `magicLens`, `objectLoading`, `clouds`, `smoke`, `plants`, `renderObject`, `human`).
- **Integration tests** combine systems into a small interactive app (e.g. `snake`).
- Pattern (`main.cpp`): construct `vke::VulkanEngine` from an `EngineConfig`, set the ImGui context, load assets via `AssetManager`, then loop `while (renderer.isActive()) { ...build GUI, submit render requests..., renderer.render(); }`, all inside a try/catch on `std::exception`.
- Shared GUI helpers live in `tests/common/`. Tests include engine headers via repo-relative paths (`<source/...>`), enabled by the root `include_directories(<repo root>)`.
- Tests consume the public engine API only; they must not reach into engine internals or modify engine behavior to work.
- `human` is the staging ground for character rendering and is the one test that is more than a `main.cpp`. It has its own [`tests/human/AGENTS.md`](tests/human/AGENTS.md).

**Animation is test-side, and deliberately so.** The engine has no animation system and gaining one is not a goal. Clips reach the engine only through `RenderObject::setJointRotationEuler` and `setPosition` — the same public calls the pose GUI makes. Keep new animation work behind that seam rather than growing it into the engine.

## AI Agent Guidelines

- Read this file before changing anything. If the change is to the humanoid asset or to the `human` test, read that subtree's AGENTS.md too.
- Understand existing patterns (the facade, manager/component split, `PipelineType` keying, RAII ownership, forward-declaration style) before introducing new ones.
- Preserve architectural consistency; prefer **extending existing systems over creating parallel ones**.
- Do not introduce new frameworks, dependencies, or large architectural rewrites without approval. Add dependencies only via `External.cmake`.
- Avoid speculative refactors. Keep changes scoped and incremental.
- When adding engine files, update `Sources.cmake`; when adding a test, update `tests/CMakeLists.txt`.
- Ask questions rather than assuming intent — especially on lifetime/ownership, threading, and long-term direction.
- Update this document when your understanding of the project meaningfully improves — and put the update in the right file.

## Living Document Notice

- AGENTS.md is a **living document** and the primary onboarding reference for AI agents.
- Reflect significant architectural, structural, workflow, or convention changes here as they happen.
- Keep it **concise and relevant** rather than letting it grow into a full architecture manual. For deep topics, add a dedicated doc — or an AGENTS.md in the subtree it belongs to — and link it here instead of expanding this file.
