# AGENTS.md - Volume surfaces

Agents load this file when they read a file in `source/components/assets/volume/`. It holds what a change here must
keep. The full notes are in [docs/architecture/volume-surfaces.md](../../../../docs/architecture/volume-surfaces.md).

- Threading: `VolumeSource::fill` and extraction run on `JobPool` workers, concurrently with the frame thread. Every
  `VolumeSurface` and `AssetManager` call stays on the frame thread, and results reach the GPU only through the
  `CompletionQueue` drained in `VolumeSurface::beginUpdate()`.
- Neighboring chunks must agree bit for bit: a vertex, its normal and its material set are computed from its edge's
  samples alone. Never introduce state that depends on which chunk computes an edge.
- A chunk's cells need samples from one before to two after; an edit invalidates every chunk whose border contains
  it. `chunkCells` is at most 64 (per-worker edge scratch is (cells+1)^3 entries).
- Cells are meshed only inside `bounds`; `sampleBounds` only feeds the normals at its faces.
- `VolumeScheduler.h`, `VolumeLoading.h` and `VolumeMaterial.h` are header-only and engine-independent, and
  `MarchingCubesExtractor.cpp` and `VolumeChunking.cpp` compile without the engine; keep them free of Vulkan and
  engine includes. Headless tests: `volumeScheduling`, `volumeLoading`, `volumeMaterials` (also reads
  `shaders/common/VolumeMaterial.glsl`), `surfaceExtraction`.
- Everything one `invalidate` schedules swaps in during one frame, and batches swap in order, during the first build
  too, whose chunks otherwise show one by one. A chunk never goes back to older samples; a batch's chunk runs one
  extraction at a time.
- A palette holds at most 16 materials; `setPalette` re-extracts nothing and retires the previous palette. The
  triplanar math is shared by the raster shader and `volume.rchit` through `common/VolumeMaterial.glsl` and mirrored
  by `VolumeMaterial.h`; change all three together.
- Live checks: the `volumeSurface` and `volumeSeams` test apps (see `tests/AGENTS.md`); a seam fix needs at least
  two tiles.
