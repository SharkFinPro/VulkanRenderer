# AGENTS.md - Test applications

Agents load this file when they read a file in `tests/`. It holds what a change here must keep, and is the home of
the test app catalog.

## Rules

- Each subdirectory is one executable: a `CMakeLists.txt` (`project(name)` + `add_executable` linking
  `VulkanEngine`) and a `main.cpp`. Register a new app in the `TESTS` list in `tests/CMakeLists.txt`, which adds the
  subdirectory, the precompiled header reuse and the `build_all` dependency.
- Tests consume the public engine API only; they must not reach into engine internals or modify engine behavior to
  work. They include engine headers by repo-relative path (`<source/...>`), enabled by the root
  `include_directories(<repo root>)`. Tests never depend on each other.
- Pattern (`main.cpp`): construct `vke::VulkanEngine` from an `EngineConfig`, set the ImGui context, load assets via
  `AssetManager`, then loop `while (renderer.isActive()) { ...build GUI, submit render requests..., renderer.render(); }`,
  all inside a try/catch on `std::exception`.
- GUI apps load assets by relative path, so they run from `bin/`. Shared GUI helpers live in `tests/common/`, runtime
  assets in `tests/assets/` (copied to `bin/assets/` at configure time).
- **Headless checks** (`agentDocs`, `cameraKeys`, `cullingMath`, `deviceRanking`, `directionalShadow`, `drawRuns`,
  `foliageLayout`, `frameLimiter`, `frameStatistics`, `frameTimeline`, `jobPool`, `lightCull`, `lightRange`,
  `modelImport`, `particleEmitter`, `particleParams`, `pickRequests`, `pipelineTypeNames`, `presentMode`,
  `rayRecursion`, `sceneMembership`, `shadowBias`, `shadowFilter`, `shutdownRegistry`,
  `surfaceExtraction`, `texture3DSize`, `textureSlots`, `uploadSchedule`, `vcpkgPins` (a `cmake -P` script, not an
  executable), `viewMasks`, `viewRules`, `volumeScheduling`,
  `volumeMaterials`, `windowPlacement`) need no GPU and are registered with CTest (`add_test`), so CI runs them. Such a test compiles the engine-independent sources it checks
  instead of linking the engine (whose shared library needs the Vulkan loader at load time), is not in the `TESTS`
  list, and refers to repo files relative to `CMAKE_CURRENT_SOURCE_DIR`, not `CMAKE_SOURCE_DIR`, which is the
  consumer's root under FetchContent. One that compiles engine headers adds `${CMAKE_CURRENT_SOURCE_DIR}/../../source`
  to its include directories, since engine files include each other by paths rooted there.
  `agentDocs` holds the agent docs to their budgets and checks their links.

## Focused feature tests

Each validates one system:

- `mousePicking`: a "Pick on click" checkbox switches to on-request picking; `--raster` turns ray tracing off,
  `--icon-shadow` shows an icon in front of a wall under a point light (the icon casts no shadow), `--twice` also
  submits every object with the `object` pipeline, and `--outline-icon` outlines the ring icon every frame.
- `multiView`: the reference for runtime views. A "Scene View" with the engine camera, and a "Views" panel whose
  "Add view" button creates "View N" with a camera of its own and "Remove" destroys it; hovering an object in any view
  outlines it. `--raster` turns ray tracing off, `--main-window` drops the dockspace and fills the main window with one
  view, `--script` adds five views (more than ImGui's texture pool holds), removes one and adds another by itself,
  resizes an undocked one every frame for 60 frames and prints the count, mean and max CPU time of the profiler's
  "Views" span over those frames, then closes the window after about 320 frames. `--preview` adds a docked "Preview"
  view with a camera of its own that shows one cube the other views do not and none of the scene's cubes (view masks),
  and `--no-masks` submits everything to every view instead, as the control.
- `shadows`: `--sun` adds a directional light, `--cascades N` and `--shadow-distance D` set its cascades,
  `--light-range R` gives the other lights a range, `--shadow-bias C,S,N` sets every light's shadow bias,
  `--shadow-filter R` its filter radius in texels, `--sun-elevation DEG` the sun's angle above the horizon,
  `--raster` turns ray tracing off, `--second-view` docks a "Second View" with a camera of its own beside the scene
  view, 190 units away at a pillar whose sun shadow only that view's cascades reach (with `--sun --raster`).
- `volumeSurface`: hold the left mouse button over the scene to add material to an edited distance field, Shift to
  carve, or tick Paint to change the material of the covered samples (a material selector over the palette). It
  starts with a textured palette of four materials from `tests/assets` (the Textured palette box returns to the
  default colors, Swap texture replaces material 0's albedo); two lights, a cube and a tunnel show the shadows, Pick
  mode and Outline check picking and outlines. `--frames N` runs scripted edits and paint strokes, reports frame
  times, edit-to-shown latency and the chunk counts, then swaps palettes and exits non-zero if that re-extracted
  anything or a 17-material palette was not refused.
- `volumeSeams`: surfaces tiling one curved field, `--tiles N` of them, shade their shared borders identically, or
  with `--no-apron` as one-sided differences; `--frames N` prints the seams' screen positions and exits.
- `swordfern`: two sword ferns with a GUI per fern; `--raster` starts with ray tracing off, `--mirror` stands a
  mirror behind them so the traced image shows them reflected, `--mirrors` stands two facing mirrors around them, so
  rays bounce between them up to the recursion limit.
- `objectLoading`: `--frames N` runs N frames and exits; `--hold-subsystems` keeps every getter's `shared_ptr` and a
  texture, model, render object, light, smoke system, particle system and mesh past the engine's scope, then drops
  them, which must leave no validation error and exit code 0; `--check-inert` (implies it) also calls the held
  subsystems after the engine is gone and exits non-zero unless the calls that need the GPU (including a particle
  system's `prepareSimulation` and reallocating `setDescription`) throw `std::logic_error`. Run it with the validation
  layer (and in a debug build, which asserts that nothing else holds the device).
- `particleEmitters`: two `ParticleSystem`s, a Fountain (cone, alpha blended) and Sparks (sphere surface, additive,
  bursts), each with a window to play, stop, restart, pause, scale time, switch presets (one preset per system has a
  different `maxParticles`, so it reallocates) and toggle looping; the app measures frame time itself. `--raster`
  turns ray tracing off; `--frames N` runs a scripted check at a fixed 1/60 s step (alive counts, a pause, a restart
  and a reallocation), prints PASS or FAIL for each and exits non-zero on a failure or when N frames do not reach the
  script's end (at least 200).
- `cubeMap`, `2D`, `crosses`, `magicLens`, `clouds`, `smoke`, `renderObject`.

## Integration tests

Combine systems into a small interactive app (e.g. `snake`).

## Benchmarks

They measure CPU cost. `--frame-rate-limit N` and `--present-mode fifo|fifoRelaxed|mailbox|immediate` set the cap and
the present mode; `--frames N` prints a summary of per-frame timings, excluding the first `--warmup` frames, with the
engine profiler's CPU stages and GPU passes, and exits.

- `manyObjects` submits many objects sharing a few low-poly meshes (12 triangles or fewer, so the run stays
  CPU-bound rather than geometry-bound) and materials, with point-light shadows and picking (`--objects N`). Its
  `render` time includes GPU and present waits, so compare runs that stay CPU-bound.
  `--ray-tracing` turns ray tracing on, and `--unique-textures N` gives the first N objects their own texture and
  specular map (2N distinct textures), to exercise the ray tracing texture array past its capacity.
- `meshStream` streams small procedural meshes through `createMesh` (or `createModel` with `--blocking`) while a
  small scene renders (`--per-frame N`, `--lifetime N` frames), reporting create-call and frame time and frames until
  ready, and exits non-zero if a mesh never became ready or stays alive after release.
