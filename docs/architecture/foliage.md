# Foliage

The root `AGENTS.md` summarizes this topic and links here. Read this file before changing the foliage pipelines, the
foliage tracer or their shaders, and update it in the same change when that behavior moves.

## What foliage is

- Foliage is procedural geometry generated on the GPU from a few parameters, cut out of a leaf texture by its alpha
  and lit without a normal or shadows. The one kind today is the sword fern (`Swordfern` in
  `renderer3D/foliage/Swordfern.h`), submitted each frame with `Renderer3D::renderSwordfern`.
- Every kind is drawn the same way whether the frame is rasterized or ray traced: both paths generate it from the
  same GLSL function, pose it at the same time and shade it with the same functions, so switching ray tracing on
  or off leaves it in place, animated in step and lit alike.
- The time is the foliage clock, seconds since `Renderer3D` was created, set once per frame by `createNewFrame` and
  carried to both paths (`FoliageSubmissions::time`).

## Shared shape, two consumers

- A kind's shape lives in one include, `shaders/foliage/<Kind>.glsl`, as a function from (strip vertex, instance,
  params, time) to a world-space point and texture coordinate (`swordfernPoint` returns a `FoliagePoint`).
- **Raster:** `<Kind>.vert` calls it with `gl_VertexIndex` and `gl_InstanceIndex` and draws triangle strips with no
  vertex input; the shared `Foliage.frag` samples the leaf texture, discards texels below
  `FOLIAGE_DISCARD_ALPHA`, and blends the rest (`colorBlendStateTransparent`), with alpha to coverage when multisampled.
- **Ray tracing:** `<Kind>.comp` calls it once per traced vertex and writes a non-indexed triangle list of world-space
  `FoliageVertex` (`FoliageVertex.glsl`, mirrored in `FoliageLayout.h`) through a buffer reference.
- The counts both sides are sized with (`stripVertexCount`, `tracedVertexCount`) and the strip-to-triangle table
  (`quadCorners`), with the push-constant structs (field offsets static_asserted), are C++ in the kind's header and
  mirrored in its shaders. The headless check `foliageLayout` checks the counts, that the table traces every strip
  triangle once, and that the shaders' constants, table and blocks match the header field for field.

## Pipelines

- `FoliagePipeline` (`pipelines/implementations/foliage/`) is what every kind shares: the raster pipeline over the
  kind's vertex shader and `Foliage.frag` (set 0: view projection at binding 0, leaf texture at 1; set 1: the lighting
  set), the leaf texture, and a `FoliageGeneratorPipeline`, the kind's compute shader with a push-constant block as
  its only input (built only where ray tracing is supported).
- It also builds the kind's velocity prepass pipeline (`VelocityFoliage.frag` over the kind's velocity vertex shader,
  single sample, no blending, cut out at `FOLIAGE_DISCARD_ALPHA`; set 0 as the raster pipeline's, set 2 the velocity
  set), kept in the class rather than under a `PipelineType` since each kind brings its own. The kind's velocity vertex
  shader evaluates its shape function twice, at the current and the previous foliage time, and its push block is the
  raster block followed by the previous time (`swordfern::VelocityPushConstant`). Both evaluations use the fern's
  current params, so the velocity covers the sway only: a param the application changes between frames (position,
  length, pitch) is not tracked and shows no motion for that frame. See [rendering.md](rendering.md#velocity-buffer).
- A kind derives from it (`SwordfernPipeline`) and adds `render` (push its params, draw its strips),
  `renderVelocity` (the same draws in the velocity prepass) and `generate`
  (push the vertex buffer address, the range and its params, dispatch one invocation per vertex in groups of 64).
  `PipelineManager` owns one per kind.

## Tracing

- `FoliageTracer` (owned by `RayTracer`) lays every submission out in one per-frame vertex buffer
  (`appendFoliageGeometry`; an empty submission gets no range), records the generators, and rebuilds one BLAS each
  frame (`ePreferFastBuild`) with a geometry per submission. Its buffers are per frame in flight, grow-only and retired
  when replaced. A compute-to-build barrier orders the vertices before the BLAS build and the hit shaders; a build
  barrier orders the BLAS before the TLAS build.
- The BLAS is the last TLAS instance: identity transform (the vertices are world space), hit group 3, facing culling
  off, mask `s_allViewClassesMask` (seen by every view's rays, camera and secondary, never by shadow rays, as foliage
  casts no shadow maps in raster), and not opaque. Every other instance is `eForceOpaque`, but for
  [cut-out objects](rendering.md#alpha-cutout), so no ray needs `gl_RayFlagsOpaqueEXT` and only those two pay for any
  hit shaders.
- Binding 10 of the ray tracing set holds a `FoliageGeometryInfo` per BLAS geometry (the vertex buffer address, the
  geometry's first vertex and its texture's index in the binding 11 array); the hit shaders find theirs with
  `gl_GeometryIndexEXT`.
- `foliage.rahit` ignores hits on texels below `FOLIAGE_DISCARD_ALPHA`, as `Foliage.frag` discards them, and
  [ray query shading](rendering.md#ray-query-shading) confirms only the others.
  `foliage.rchit` lights the hit with `foliageLighting`, taking its lights as
  [every hit does](lighting-and-shadows.md#light-hierarchy), since a hit can lie outside the view and its
  [light tiles](lighting-and-shadows.md#light-tiles) (which `Foliage.frag` walks), and blends it over a continuation
  ray by alpha squared, the
  opacity alpha to coverage and blending give a raster texel together, while reporting the leaf's own hit distance as
  raster writes its depth. Both hit shaders sample with gradients from the ray cone, which gives them raster's
  anisotropic filtering on camera and secondary rays alike
  ([rendering.md](rendering.md#ray-tracing); `FoliageHit.glsl`).

## Adding a kind (grass, trees)

1. A params struct and its counts in `renderer3D/foliage/<Kind>.h`, a span for it in `FoliageSubmissions`, and
   `Renderer3D::render<Kind>` with its per-frame list (cleared in `createNewFrame`, drawn in `render`, passed to
   `doRayTracing`).
2. `shaders/foliage/<Kind>.glsl` with the shape function, `<Kind>.vert` and `<Kind>.comp` calling it, and
   `Velocity<Kind>.vert`, which poses the shape at the current and the previous time and outputs the two clip
   positions as `VelocitySwordfern.vert` does. The fragment, any hit, closest hit and velocity fragment shaders are
   shared and need nothing.
3. Its push-constant structs in its header, with the velocity block (the raster block, then the previous time) and its
   layout check, and `<Kind>Pipeline : FoliagePipeline` with its texture, its `render`, `renderVelocity` and
   `generate`, and the velocity vertex shader and block size in its `FoliagePipeline` options; a `PipelineManager`
   member, render call (and its velocity one, called by `Renderer3D::renderVelocity`) and getter.
4. In `FoliageTracer::layoutGeometries`, a loop appending the kind's ranges with its texture, and in
   `recordGenerators`, the kind's `generate`.
5. Its counts, tables and layouts in the `foliageLayout` check, and a test app.
