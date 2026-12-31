# Volume surfaces

The root `AGENTS.md` summarizes this topic and links here. Read this file before changing the code it describes,
and update it in the same change when that behavior moves. The code lives in `source/components/assets/volume/`,
`Renderer3D` and `source/shaders/volumeSurface/`; meshes go through `Mesh` and the upload queue
([resources.md](resources.md)).

## The source

- `AssetManager::createVolumeSurface` draws the zero set of a signed distance field the application owns, which the
  engine pulls instead of receiving.
- An application-implemented `VolumeSource` (`assets/volume/VolumeSource.h`) fills one `float` distance (in cells,
  negative inside) and one `uint8_t` material per integer sample of a region on request, and the application reports
  changes with `VolumeSurface::invalidate`; the engine keeps no copy of the samples.
- `VolumeSource::sampleBounds` (default: the bounds) is the box of samples `fill` can answer: cells are meshed only
  inside `bounds`, and the samples around them feed only the normals at its faces, so surfaces tiling one field
  shade their shared faces identically.

## Threading

`fill` runs on `JobPool` workers, several at once and concurrently with the frame thread, so an edit and its
`invalidate` call must appear atomic to it (hold a `std::shared_mutex` exclusively across both, shared in `fill`).
All `VolumeSurface` and `AssetManager` calls stay on the frame thread.

## Chunks and extraction

- `VolumeChunkGrid` splits the bounds into chunks of `chunkCells` cells; a chunk's cells need the samples from one
  before to two after (the edge endpoints plus their central-difference neighbors), so an edit also touches the
  neighbors whose borders contain it.
- A `SurfaceExtractor` (the seam; today `MarchingCubesExtractor`) turns each chunk's samples into a `SurfaceMesh` on a
  worker, with one vertex per crossing edge and material set computed from that edge's samples alone, so neighboring
  chunks agree bit for bit.
- Materials per vertex: a vertex's own material is its edge's inside sample's; a triangle whose corners differ in
  material gets copies of its vertices listing the triangle's up to three materials in ascending slots with the full
  weight on their own, so the weights blend across it. That leaves material boundaries unwelded in the index buffer
  but continuous in position and normal.
- Results come back through a `CompletionQueue`, and `AssetManager::updateVolumeSurfaces()` (once a frame, after the
  upload queue's `beginFrame`) turns them into `Mesh`es within the [mesh time budget](#mesh-time-budget).
- `chunkCells` is at most 64, since each worker keeps edge scratch of (cells+1)^3 entries.

## Scheduling

`VolumeScheduler` (header-only, engine-independent; headless test `volumeScheduling`) keeps the batches:

- Everything one `invalidate` schedules swaps in during one frame, once every chunk has a result and every mesh is
  ready, and batches swap in order. An edit schedules every chunk that reads a changed sample, so a shown chunk and an
  edited neighbor change together and no crack opens between them.
- An edit of a chunk whose job has not started shares that job. One whose job has started or finished but not been
  delivered gets one follow-up extraction once that result arrives (edits meanwhile share it, so a chunk runs one
  extraction at a time and the older result still shows). One whose result was delivered gets a new job.
- An absorbing batch also takes every batch opened after the absorbed one, so nothing swaps ahead of an absorbed
  entry.

## First build

The chunks of a new surface belong to no batch: each shows as soon as its own mesh is ready, and one whose result has
no surface counts as shown once the result is in. A failed extraction also ends a chunk's first build.

An edit during the first build takes over the chunks it touches and leaves the others building:

- A chunk not shown yet joins the edit's batch, so it first appears in the same frame as the rest of the edit, the
  shown chunks included, which keep their old meshes until then.
- Its job is submitted again at an edit's priority if it has not started. A started or delivered one is replaced, and
  its result or a mesh still uploading is discarded: it may have read the samples from before the edit.

So the guarantee of an edit is the same during loading: its chunks change in one frame, and no chunk ever goes back to
older samples. What it does not cover is a follow-up (above): a chunk whose job an earlier *edit* already started shows
that older result first. Chunks the edit does not touch may show before or after it; they read no changed sample.

### Order

`VolumeLoading.h` (header-only, engine-independent; headless test `volumeLoading`) orders and paces the first build:

- A chunk's key is its distance to the nearest camera that draws the surface, in world units, counted twice over when
  no camera's frustum holds it, so chunks in view fill in first and the rest is not left to the end.
- The cameras are every view of the frame, and the model matrices and view masks are those of the surface's last
  submitting frame. A surface never submitted counts as drawn untransformed in every view, one no view draws is ordered
  by all of them, and one scaled flat comes after the others. Before the first frame lays a view out, each counts as
  16:9. Without any view, chunks build in grid order.
- Only a window of first-build extractions is at the job pool or waiting for a mesh at once, per surface: 48 a worker,
  from 256 to 1024. Each update tops that window up with the nearest waiting chunks, so a camera that turns changes what
  comes next and finished results take bounded memory. Meshes are created nearest first across all surfaces.
- First-build jobs run at pool priorities below an edit's, the nearer the higher. A stream of edits that keeps every
  worker busy therefore holds the first build back until it lets up.

### Mesh time budget

`RenderingManager::setVolumeMeshTimeBudget` (`EngineConfig::Rendering::volumeMeshMillisecondsPerFrame`, default 2) is
the CPU time a frame may spend creating volume meshes, for all surfaces together. `VolumeMeshPacer` measures each
creation and predicts the next from its size:

- Edits come first, the surfaces taking turns. 16 of their meshes are created every frame whatever they cost, and one of
  the first build, so neither a slow machine nor a stream of edits stops the other; beyond that a mesh predicted to
  overrun waits.
- A mesh there is no memory for, which may first wait for the GPU ([resources.md](resources.md#running-out-of-memory)),
  counts against the frame like any other and is reported on `std::cerr`. Its chunk goes on as after a failed
  extraction: it keeps what it showed, or stays empty, until an edit extracts it again.
- While the upload queue already holds a frame's worth of bytes (`setUploadBytesPerFrame`), only that one first-build
  mesh is created: more would only queue up.
- The first frame that creates meshes creates only those minimums and the second has half the budget, since the
  driver's first uploads and acceleration structure builds cost those frames a few milliseconds of their own.
- Swapping, submitting jobs and releasing old meshes are not in the budget, and neither is recording the meshes'
  uploads, which takes the frame up to about as long again. The `Volume surfaces` CPU span
  ([profiling.md](profiling.md)) times the whole update without that recording.

A faster machine creates more meshes in the budget and extracts more on more workers. A large budget at a low frame
rate is limited by the window instead, which is refilled once a frame.

### Pending work

`VolumeSurface::pendingFraction()` is the share of the chunks with a change not shown yet (the first build included),
and `pendingFraction(point, radius)` that share among the chunks whose boxes come within `radius` of `point`, in the
surface's local space, the space of `invalidate`. It is 0 when no chunk is that near, so an application can hold a
loading screen until it reaches 0 around the player.

## Drawing

- `Renderer3D::renderVolumeSurface(surface, model, &picked)` gives a surface the standing of a model in every pass,
  through the same draw-slot machinery ([rendering.md](rendering.md)); `renderObject` rejects the volume pipelines.
- Its meshes use `VolumeVertex` (position, normal, four material ids and weights) and five pipelines:
  `volumeSurface` in the scene pass, lit by the scene's point and spot lights with shadow lookups and shown
  double-sided, plus `volumeSurfaceShadow`, `volumeSurfacePointLightShadowMap`, `volumeSurfaceMousePicking` and
  `volumeSurfaceOutlineMask`, which reuse the object shaders with the position-only volume vertex input.
- A submission has one object table entry shared by all its chunks (after the render submissions' and outlines'),
  and every pass's draw items are the chunks of the displayed meshes (`DrawItem::mesh`, drawn with `Mesh::draw`),
  culled per chunk by its world bounds, computed once per frame: against the camera in the scene, picking and outline
  lists, against the frustum of each spot light with a shadow map and each shadow-casting directional light, and
  against each cube face's frustum of each point light with a shadow map.
- `VolumeSurface::setCastsShadows` (default true) controls whether it casts into shadow maps; it always receives
  them.
- A non-null flag makes it pickable (`PickResult::volumeSurface` is set instead of `renderObject`, and
  `triangleIndex` is then per chunk mesh and has no stable meaning),
  `Renderer3D::renderOutline(surface, model, color)` outlines it, and `getVolumeChunkCounts` reports chunks drawn
  versus displayed.

## Materials

- A `VolumeMaterial` (`VolumeMaterial.h`, header-only rules; headless test `volumeMaterials`) is an albedo and a
  specular `Texture2D` (null specular: white; null albedo: the material's `color`, white by default, each component
  in [0, 1]; a set albedo is not tinted) and a texture scale.
- `VolumeSurface::setPalette` takes up to 16 of them (empty restores the default of 8 flat colors,
  `s_defaultVolumeColors`). A `VolumePalette` copies them into two `Texture2DArray`s (layer = material index; every
  layer has the largest source's extent, with a smaller source scaled up for the levels it lacks, so replacing a texture
  means calling `setPalette` again) with a uniform buffer of scales and the descriptor set, which is set 1 of the
  `volumeSurface` pipeline
  (`getVolumeMaterialDescriptorSetLayout`; `DrawItem`/`DrawRun::palette`, not a grouping key, rebinds it when a
  run's differs).
- The copies are made on the GPU from textures that hold all of their levels uncompressed. Any other, one with fewer
  levels or a [compressed](resources.md#texture-compression) one, is read again before `setPalette` returns, from the
  derived data cache or its file, with the `JobPool`'s free workers. What is made uncompressed for a compressed texture
  is not stored in the cache, so its file must still be there, and each new palette decodes it again. When it cannot be
  read `setPalette` throws `std::runtime_error` and the surface keeps its palette.
- The colors and textures of a palette are colors in the [lighting space](rendering.md#lighting-space): the arrays have
  an sRGB format in `linear`, and a texture loaded as `TextureContent::data` is refused (`std::invalid_argument`).
- A material index at or above the palette size wraps. Setting a palette extracts nothing again, and the previous one
  is retired.
- `VolumeSurface.frag` blends the up to four materials of a fragment by the interpolated vertex weights, each sampled
  triplanar (weights from the normal, `triplanarWeights`, mirrored by the shader and checked by `volumeMaterials`)
  with `textureGrad`; zero-weight materials and negligible projections are skipped, so the worst case is 24 samples.

## Ray tracing

- Under ray tracing a surface is traced like a render object: each displayed chunk of a submitted surface (unculled,
  so off-screen chunks still reflect and shadow) is a TLAS instance of the chunk mesh's BLAS
  (`MeshCreateInfo::buildBLAS`), double-sided, with its own hit group (`volume.rchit`, which reads the chunk's
  vertices and indices (`VolumeHit.glsl`, shared with [ray query shading](rendering.md#ray-query-shading)) through the
  device addresses in a per-frame `VolumeChunkInfo` table, binding 8 of the ray
  tracing set).
- Traced surfaces get the same palette: each distinct palette of the frame (first-seen order, at most
  `s_maxTracedVolumePalettes` = 32; chunks of any further one use the first) puts its albedo and specular arrays in
  binding 9 of the ray tracing set (`volumePaletteArrays[64]`, 2i and 2i + 1, partially bound; the object textures
  are binding 11), and each `VolumeChunkInfo` (32 bytes) carries the palette index and the device address of its
  uniform block.
- `volume.rchit` blends the corner weights by barycentrics and samples with `textureGrad`, its gradients the ray
  cone's footprint projected per axis ([rendering.md](rendering.md#ray-tracing)), with the triplanar math shared with
  the raster shader in
  `common/VolumeMaterial.glsl`.
- The instance mask's bits 0..6 are the view classes that see the chunk (its submission's view mask) and bit 7 casts
  traced shadows (set unless `setCastsShadows(false)`); shadow rays use that bit
  ([rendering.md](rendering.md#view-masks)). It is lit by traced shadows and has no reflection or refraction.
  Picking and outlines stay raster passes.
