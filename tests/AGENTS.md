# AGENTS.md - Test applications

Agents load this file when they read a file in `tests/`. It holds what a change here must keep, and is the home of
the test app catalog.

## Rules

- Each subdirectory is one executable: a `CMakeLists.txt` (`project(name)` + `add_executable` linking
  `VulkanEngine`) and a `main.cpp`. Register a new app in the `TESTS` list in `tests/CMakeLists.txt`
  (subdirectory, precompiled header reuse, `build_all`).
- Tests consume the public engine API only; they must not reach into engine internals or modify engine behavior to
  work. They include engine headers as `<source/...>` (the root `include_directories`). Tests never depend on each other.
- Pattern (`main.cpp`): build `vke::VulkanEngine` from an `EngineConfig`, set the ImGui context, load assets, then
  loop `while (renderer.isActive()) { GUI, submissions, renderer.render(); }`, inside a try/catch on `std::exception`.
- GUI apps load assets by relative path, so they run from `bin/`. Shared GUI helpers live in `tests/common/`, runtime
  assets in `tests/assets/` (copied to `bin/assets/` at configure time).
- **Headless checks** (`agentDocs`, `blendStates`, `bloom`, `cameraKeys`, `cloudMarch`, `computeDispatch`,
  `cullingMath`, `curtainNormals`,
  `deviceRanking`, `directionalShadow`, `draw2DRuns`, `drawRuns`, `exposure`, `fog`, `foliageLayout`, `fontSelection`,
  `frameLimiter`, `frameStatistics`, `frameTimeline`, `jobPool`, `lightCull`, `lightRange`, `lightSelection`,
  `lightShading`, `modelImport`, `particleBounds`,
  `particleEmitter`, `particleParams`, `particleSort`, `pickRequests`, `pipelineTypeNames`, `postChain`,
  `presentMode`, `rayCone`, `rayRecursion`, `refraction`, `sceneMembership`, `shadowBias`,
  `shadowFilter`, `shutdownRegistry`,
  `smokeMotion`,
  `surfaceExtraction`, `surfaceFormat`, `temporal`, `texture3DSize`, `textureSlots`, `titleBarHitTest`,
  `uploadSchedule`, `utf8`,
  `vcpkgPins` (a `cmake -P` script), `velocity`, `viewMasks`, `viewRules`, `volumeScheduling`, `volumeMaterials`,
  `windowPlacement`) need no GPU and are registered with CTest
  (`add_test`), so CI runs them. Such a test compiles the engine-independent sources it checks instead of linking the
  engine (its shared library needs the Vulkan loader), is not in the `TESTS` list, and refers to repo files relative to
  `CMAKE_CURRENT_SOURCE_DIR`, not `CMAKE_SOURCE_DIR`, which is the consumer's root under FetchContent. One that compiles
  engine headers adds `${CMAKE_CURRENT_SOURCE_DIR}/../../source` to its include directories, since engine files include
  each other by paths rooted there. `agentDocs` holds the agent docs to their budgets and checks their links.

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
  "Views" span over those frames, then closes the window after about 320 frames. `--preview` docks a "Preview" view
  that alone draws one cube and draws none of the scene (view masks); `--no-masks` is the control.
- `shadows`: `--sun` adds a directional light, `--cascades N` and `--shadow-distance D` set its cascades, `--light-range
  R` gives the other lights a range, `--shadow-bias C,S,N` sets every light's shadow bias, `--shadow-filter R` its
  filter radius in texels, `--sun-elevation DEG` the sun's angle above the horizon, `--raster` turns ray tracing off,
  `--second-view` docks a "Second View" with a camera of its own beside the scene view, 190 units away at a pillar whose
  sun shadow only that view's cascades reach (with `--sun --raster`). `--tonemap clamp|reinhard|aces|neutral`,
  `--exposure EV` and `--auto-exposure` set the views' post processing, which the "Post Processing" section of Scene
  Options changes per view; `--bloom`, `--bloom-intensity F` and `--bloom-threshold F` turn bloom on and set it, and
  `--bloom-toggle N` flips bloom on the first view every N frames (to validate the create and retire path). `--taa`
  turns temporal anti-aliasing on, `--taa-weight F` (0.02 to 0.5) sets its current weight, and the hidden `--taa-toggle
  N` flips it on the first view every N frames; the shared `parsePostProcessArgs` reads `--taa` and `--taa-weight` for
  `cubeMap`, `magicLens`, `mousePicking` and `renderObject` too. `--fog` turns volumetric fog on, `--fog-density F`,
  `--fog-anisotropy F` (within (-0.95, 0.95)) and `--fog-ambient F` set it, the shared parser reads them too, and the
  hidden `--fog-toggle N` flips it on the first view every N frames. `--debug-view velocity` shows the views' velocity
  buffer, and the hidden `--orbit-camera` moves the first view's camera around the scene, spins an object and adds a
  curtain, a textured plane and a fern, so the buffer has motion on every pipeline it draws.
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
- `rayTracing`: a checkered floor at a shallow angle and a mirror on it, for traced texture filtering (`--scene
  checker`, the default). `--raster` turns ray tracing off, `--main-window` fills the main window with the view and no
  ImGui, `--camera X,Y,Z` places the camera, `--slide` moves it a fixed step each frame to show shimmer, and `--frames
  N` runs N frames, prints the mean and median GPU time of the "Trace" span after 60 warm-up frames, and exits.
- `glass`: traced glass, black bars behind a turned slab that covers their lower half and a ball in front of a
  picture; `--raster`, `--main-window`, `--camera X,Y,Z`, and `--frames N` prints the GPU time of the trace.
- `objectLoading`: `--frames N` runs N frames and exits; `--hold-subsystems` keeps every getter's `shared_ptr` and a
  texture, model, render object, light, smoke system, particle system and mesh past the engine's scope, then drops
  them, which must leave no validation error and exit code 0; `--check-inert` (implies it) also calls the held
  subsystems after the engine is gone and exits non-zero unless the calls that need the GPU (including a particle
  system's `prepareSimulation` and reallocating `setDescription`) throw `std::logic_error`. Run it with the validation
  layer (and in a debug build, which asserts that nothing else holds the device). `--check-null` makes every checked
  public call with a null before the first frame and exits non-zero unless each throws `std::invalid_argument` naming
  the call and argument (and the documented null no-ops do not throw), then runs the frames (60 without `--frames`).
- `particleEmitters`: a Fountain, Sparks and Fire, each with a window to play, stop, restart, pause, scale time, switch
  presets (Streaks and Ripples show the velocity and horizontal facings) and toggle looping. `--preset E P` (repeatable)
  starts emitter E on preset P; `--second-view` adds a second camera; `--raster` turns ray tracing off; `--frames N`
  runs a scripted check at 1/60 s steps, failing on an error or if N (at least 230) frames do not reach its end.
- `particleSimulation`: scripted GPU particle checks (bounds, culling, the sort); `--raster` as above,
  `--profile N` times 100k particles.
- `customTitleBar`: an application-drawn title bar; flags in its `main.cpp` header comment.
- `2D`: 2D shapes and text over the sky. `--scene NAME` fills the main window with one small scene and no ImGui, so a
  capture shows the scene's colors: `single`, `single-triangle`, `single-ellipse`, `single-text` (one white shape
  alone), `transform` (ellipses beside rectangles under the same transforms), `alpha` (each kind at half alpha on
  black) and `order` (shapes of different kinds and text under see-through ones).
- `clouds`: a ray traced cloud over a ground. `--row` makes it small, with a row of cubes passing through its box,
  `--freeze` holds it still so captures compare, `--camera X,Y,Z` sets where the camera starts.
- `smoke`: smoke systems over a floor; `--offset D` moves the floor, lights, systems and camera D along x, so a run far
  from the origin can be compared with one at it.
- `cubeMap`, `crosses`, `magicLens`, `renderObject`. `cubeMap`, `magicLens` and `renderObject`
  take `--debug-view velocity`, which shows their views' velocity buffer (so the prepass meets the cube map, magnify
  whirl mosaic and the dots pipelines), and the hidden `renderObject --cycle-pipelines` steps through its pipeline types
  every 120 frames.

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
- `manyLights` hovers `--point-lights N` (default 100) and `--spot-lights N` (default 0) shadow casting lights over a
  grid of cubes, and adds `--directional-lights N` dim suns. `--camera-x F` moves the fixed camera along x, `--reverse`
  submits the lights in reverse order (the image should match), `--raster` turns ray tracing off. `--no-shadows` makes
  the lights cast none, `--shadow-maps N` limits the maps of each type, `--late-shadow-maps N` sets that limit halfway
  through the frames, and `--toggle-shadows N` switches the shadows every N frames. `--frames N` prints device memory,
  the point and spot shadow maps drawn per frame with their GPU time and the CPU frame time, and exits non-zero above
  the limit of a type, or in raster unless one map per light up to the limit was drawn (not checked while toggling).
  It does not take the flags above except `--frames`.
- `meshStream` streams small procedural meshes through `createMesh` (or `createModel` with `--blocking`) while a
  small scene renders (`--per-frame N`, `--lifetime N` frames), reporting create-call and frame time and frames until
  ready, and exits non-zero if a mesh never became ready or stays alive after release.
