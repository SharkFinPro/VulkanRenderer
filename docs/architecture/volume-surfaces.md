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
- Results come back through a `CompletionQueue`, and `VolumeSurface::update()` (called by
  `AssetManager::updateVolumeSurfaces()` right after the upload queue's `beginFrame`) turns them into `Mesh`es (at
  most 16 per update, the rest wait a frame).
- `chunkCells` is at most 64, since each worker keeps edge scratch of (cells+1)^3 entries.

## Scheduling

`VolumeScheduler` (header-only, engine-independent; headless test `volumeScheduling`) keeps the batches:

- Everything one `invalidate` schedules swaps in during one frame, once every chunk has a result and every mesh is
  ready, and batches swap in order.
- An edit of a chunk whose job has not started shares that job. One whose job has started or finished but not been
  delivered gets one follow-up extraction once that result arrives (edits meanwhile share it, so a chunk runs one
  extraction at a time and the older result still shows). One whose result was delivered gets a new job.
- An absorbing batch also takes every batch opened after the absorbed one, so nothing swaps ahead of an absorbed
  entry.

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
  `s_defaultVolumeColors`). A `VolumePalette` copies them into two `Texture2DArray`s (layer = material index; sources
  are blitted to the largest source's extent, so replacing a texture means calling `setPalette` again) with a uniform
  buffer of scales and the descriptor set, which is set 1 of the `volumeSurface` pipeline
  (`getVolumeMaterialDescriptorSetLayout`; `DrawItem`/`DrawRun::palette`, not a grouping key, rebinds it when a
  run's differs).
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
