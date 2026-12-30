# AGENTS.md - Test applications

What a change in `tests/` must keep, and the test app catalog.

## Rules

- Each subdirectory is one executable: a `CMakeLists.txt` (`project` + `add_executable` linking
  `VulkanEngine`) and a `main.cpp`. Register a new app in the `TESTS` list in `tests/CMakeLists.txt`
  (subdirectory, precompiled header reuse, `build_all`).
- Tests consume the public engine API only, never engine internals, nor change engine behavior to work. They
  include engine headers as `<source/...>` (the root `include_directories`).
- Pattern (`main.cpp`): `takeSharedFlags` first, build `vke::VulkanEngine` from `testConfig(config)`
  (`tests/common/testConfig.h`), set the ImGui context, load assets, then loop `while (renderer.isActive()) { GUI,
  submissions, renderer.render(); }`, inside a try/catch on `std::exception`.
- `testConfig` turns the derived data cache off unless `--cache-dir DIR` is given, so no run depends on an earlier one
  or fills the user's cache. `--compression none|fast` sets texture compression in every app.
- GUI apps load assets by relative path, so they run from `bin/`. Shared GUI helpers live in `tests/common/`, runtime
  assets in `tests/assets/` (copied to `bin/assets/` at configure time).
- **Headless checks** need no GPU and are registered with CTest (`add_test` in `tests/CMakeLists.txt`), so
  CI runs them. Such a test compiles the engine-independent sources it checks instead of linking the engine (which
  needs the Vulkan loader), is not in the `TESTS` list, and refers to repo files relative to
  `CMAKE_CURRENT_SOURCE_DIR`, not `CMAKE_SOURCE_DIR`, which is the consumer's root under FetchContent. One that compiles
  engine headers adds `${CMAKE_CURRENT_SOURCE_DIR}/../../source` to its include directories, where engine includes
  are rooted. `agentDocs` holds the agent docs to their budgets and checks their links.
- The pipeline parameter sliders are `tests/common/pipelineGui.h`; an app shows them only while the raster pipeline
  draws.

## Focused feature tests

One system each. `--raster` turns ray tracing off wherever an app has it.

- `mousePicking`: a "Pick on click" checkbox switches to on-request picking; `--icon-shadow` shows an icon, which casts
  no shadow, before a wall under a point light, `--twice` also submits every object with the `object` pipeline, and
  `--outline-icon` outlines the ring icon every frame. `--render-scale F` renders below the shown size; `--pick-check`
  checks that picks hit the pixel under a cursor it sets itself, then exits.
- `multiView`: the reference for runtime views. A "Scene View" with the engine camera, and a "Views" panel whose "Add
  view" button creates "View N" with a camera of its own and "Remove" destroys it; hovering an object in any view
  outlines it. `--main-window` fills the main window with one view, `--script` adds, removes and resizes views by
  itself, prints the profiler's "Views" span, destroys views through `getViews()`'s own entries and exits after ~320
  frames. `--preview` docks a "Preview"
  view that alone draws one cube and draws none of the scene (view masks); `--no-masks` is the control.
- `shadows`: `--sun` adds a directional light, `--cascades N` and `--shadow-distance D` set its cascades,
  `--light-range R` gives the other lights a range, `--shadow-bias C,S,N` sets every light's shadow bias,
  `--shadow-filter R` its filter radius in texels, `--sun-elevation DEG` the sun's angle above the horizon,
  `--second-view` docks a second view 190 units away at a pillar whose sun shadow only its cascades reach (with
  `--sun --raster`). `--tonemap clamp|reinhard|aces|neutral`,
  `--exposure EV` and `--auto-exposure` set the views' post processing; `--bloom`,
  `--bloom-intensity F` and `--bloom-threshold F` set bloom, `--taa` turns temporal anti-aliasing on and
  `--taa-weight F` (0.02 to 0.5) sets its current weight; the shared `parsePostProcessArgs` reads `--taa` and `--taa-weight` for `cubeMap`,
  `magicLens`, `mousePicking` and `renderObject` too. `--fog` turns volumetric fog on, `--fog-density F`,
  `--fog-anisotropy F` (within (-0.95, 0.95)) and `--fog-ambient F` set it, and the shared parser reads them too.
  `--fog-detail low|full`, `--render-scale F`, `--render-height N` and `--msaa auto|off|2|4|8` (in `manyLights` too) set
  quality, as do `--shadow-size N`, `--max-cascades N`, `--shadow-samples 1|4|16`, `--min-caster-texels F` and
  `--no-specular` (in both); `--second-view-unshadowed` is the second view's. Hidden: `--X-toggle N` switches X every N
  frames (`bloom`, `taa`, `fog`, `fog-detail`, `resolution`, `msaa`, `shadow-quality`).
  `--frames N` prints GPU times and exits.
  `--debug-view velocity` shows the views' velocity buffer (`gbufferColor`...:
  the G-buffer), `--forward` shades its views forward (as in `manyLights` and others), and the
  hidden `--orbit-camera` moves the first view's camera around the scene, spins an object and adds a curtain, a
  textured plane and a fern, so each velocity pipeline draws motion.
- `volumeSurface`: the left mouse button adds material to an edited distance field, with Shift it carves; or tick
  Paint. Two lights, a cube and a tunnel show the shadows, Pick mode and
  Outline check picking and outlines. `--frames N` runs scripted edits and paint strokes, reports frame
  times, edit-to-shown latency and the chunk counts, then swaps palettes and fails if that re-extracted
  anything or a 17-material palette was not refused.
  `--large` times a 4732-chunk surface filling in (flags in `LargeScene.h`).
- `volumeSeams`: surfaces tiling one curved field, `--tiles N` of them, shade their shared borders identically, or
  with `--no-apron` as one-sided differences; `--frames N` prints the seams' screen positions and exits.
- `conveyor`: scrolling textures on belts and a cut out plane; flags in its `main.cpp` header comment.
- `swordfern`: two sword ferns with a GUI per fern; `--mirror` stands a mirror behind them so the traced image shows
  them reflected, `--mirrors` stands two facing mirrors around them, so rays bounce between them up to the recursion
  limit. `--light-range R` gives the lights a range.
- `rayTracing`: a checkered floor and a mirror on it, for traced texture filtering; `--raster`, `--main-window`,
  `--camera X,Y,Z`, `--slide` (moves the camera, to see shimmer) and `--frames N` as in `glass`.
- `twoSided`: a two-sided sheet seen and lit from either side; flags in its `main.cpp` header comment.
- `cutout`: an alpha cut-out fence; `--check` fails on a wrong pick.
- `glass`: traced glass, black bars behind a turned slab that covers their lower half and a ball in front of a
  picture; `--raster`, `--main-window`, `--camera X,Y,Z`, and `--frames N` prints the GPU time of the trace.
- `objectLoading`: `--frames N` runs N frames, then exits; `--hold-subsystems` keeps every getter's `shared_ptr` and a
  resource of each kind past the engine's scope, then drops them, which must leave no validation error and exit code
  0; `--check-inert` (implies it) also calls the held subsystems after the engine is gone and fails unless the calls
  that need the GPU throw `std::logic_error`. Validate it in a debug build, which asserts that nothing else holds
  the device. `--check-null` passes a null to every checked public call and fails unless each throws
  `std::invalid_argument` naming the call and argument (documented no-ops aside), then runs the frames (default 60).
  `--check-lights` does so with the values light setters and create calls must refuse, and `--check-assets` with a
  missing file, one of another kind and too large a font, expecting `std::runtime_error` naming the file.
  `--check-model-files` compares `ModelFile` and path loads and checks render object matrices.
  `--check-allocations` checks allocation counts, `--check-mips` changing textures' mip levels (not with
  `--compression fast`), `--check-compression` texture compression (nor this with `none`), `--check-residency` and
  `--check-short-residency` texture residency, `--check-geometry` and `--check-short-geometry` that of models (run
  them with and without `--cache-dir`).
- `particleEmitters`: a Fountain, Sparks and Fire, each with a window of playback controls, presets and looping.
  `--preset E P` (repeatable) starts emitter E on preset P; `--second-view` adds a camera, `--no-sort` and `--sort-toggle N` control particle sorting; `--frames N` runs a scripted
  check at 1/60 s steps, failing on an error or if N (at least 230) frames do not reach its end.
- `particleSimulation`: scripted GPU particle checks (bounds, culling, the sort); `--profile N` times 100k,
  `--fog-check` shows `FogScene.h`.
- `customTitleBar`: an application-drawn title bar; flags in its `main.cpp` header comment.
- `2D`: 2D shapes and text over the sky. `--scene NAME` fills the main window with one small scene and no ImGui, so a
  capture shows its colors: `single`, `single-triangle`, `single-ellipse`, `single-text` (one white shape alone),
  `transform` (ellipses beside rectangles under the same transforms), `alpha` (each kind at half alpha on black) and
  `order` (shapes of different kinds and text under see-through ones).
- `clouds`: a ray traced cloud over a ground. `--row` passes cubes through a small one, `--shadows` casts its
  shadow on a floor and a volume surface, `--freeze` stops it; `--camera X,Y,Z`
  and `--frames N` as in `glass`.
- `sky`: a Sky window switches presets and edits every `SkySettings` value; flags in its `main.cpp` header comment.
- `smoke`: smoke systems over a floor; `--offset D` moves the floor, lights, systems and camera D along x, to test far
  from the origin; `--light-range R` gives the lights a range.
- `cubeMap`, `crosses`, `magicLens`, `renderObject`. All but `crosses` take `--debug-view velocity`, which shows their
  views' velocity buffer (so the prepass meets the cube map, magnify whirl mosaic and the dots pipelines). The hidden
  `renderObject --cycle-pipelines` steps through its pipeline types every 120 frames; `renderObject --pipeline NAME`
  starts on one of them (spelled as `pipelineTypeName` does: `bumpyCurtain`, `curtain`, `ellipticalDots`,
  `noisyEllipticalDots`, `object`), and `--two-parameters` draws a second object beside the first with the same pipeline
  and model but other parameters (`object` has none).

## Integration tests

Combine systems into an interactive app (e.g. `snake`).

## Benchmarks

`--frame-rate-limit N` and `--present-mode fifo|fifoRelaxed|mailbox|immediate` set the cap and the present mode
(`mailbox` if not given, since vsync would hold the timings); `--frames N` sums up per-frame timings, excluding the
first `--warmup` frames, with the engine profiler's CPU stages and GPU passes, and exits.

- `manyObjects` submits many objects sharing a few meshes (12 triangles or fewer, so the run stays CPU-bound) and
  materials, with point-light shadows and picking (`--objects N`). Its `render` time includes GPU and present waits,
  so compare only CPU-bound runs.
  `--ray-tracing` turns ray tracing on, and `--unique-textures N` gives the first N objects their own texture and
  specular map (2N distinct textures), to exercise the ray tracing texture array past its capacity.
- `memoryStress` fills device memory with large models and textures; exits 3 when out of it. `--reload` loads the scene
  twice, `--cycle-levels N` streams mips, `--cycle-models N` models' levels, `--budget-mib M --fly` tests residency.
  Of the flags above it takes only `--frames` and `--warmup`; its `main.cpp` header lists the rest.
- `manyLights` hovers `--point-lights N` (default 100) and `--spot-lights N` shadow casting lights over a grid of cubes;
  its `main.cpp` header lists the other flags (suns, light range and height, moving lights, shadow limits, light tiles,
  quality). `--frames N` prints memory, shadow maps drawn and CPU and GPU times, and fails on a wrong shadow map count.
  Of the flags above it takes only `--frames`.
- `meshStream` streams small meshes through `createMesh` (`createModel` with `--blocking`) while a small scene renders
  (`--per-frame N`, `--lifetime N` frames), reports times and frames until ready, and fails if a mesh never
  became ready or outlives its release.
