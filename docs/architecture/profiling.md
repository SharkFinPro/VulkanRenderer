# Profiling

The root `AGENTS.md` summarizes this topic and links here. Read this file before changing `Profiler`, the CPU stages
or GPU passes it times, or the statistics it reports, and update it in the same change.

`Profiler` (`source/components/profiler/`) measures every frame: how long the CPU spent on it and where, how long the
GPU spent on it and in which pass, and what the frame recorded and kept resident. `RenderingManager` owns it; an
application reads the latest finished frame:

```cpp
const auto profiler = engine.getRenderingManager()->getProfiler();

// Between frames:
const vke::FrameStatistics& frame = profiler->getFrameStatistics();

frame.cpu.frameMilliseconds;   // start of render() to the start of the next one
frame.cpu.workMilliseconds();  // of that, not blocked
frame.gpu.frameMilliseconds;   // GPU time, when frame.gpu.available
frame.commands.drawCalls;
```

The reference is valid while the profiler lives and changes during `render()`; copy what must outlive the next frame.
The test apps show it under Scene Options, Frame Statistics (`displayFrameStatistics` in `tests/common/gui.h`), and
`manyObjects --frames N` prints each stage's and pass's distribution.

## One frame, reported late

Every field of `FrameStatistics` describes the same frame, `frameNumber` (the count of `render()` calls). A frame is
published once the GPU has finished it, which is when its frame-in-flight slot comes round again: `maxFramesInFlight`
frames after it was rendered. Nothing ever waits for the GPU to produce statistics, and none are published before the
first frame finishes (`frameNumber` 0).

## CPU spans

A CPU span is a scope timed with `steady_clock`: `CpuProfileScope` (or `beginCpuSpan` / `endCpuSpan`). Spans nest
by scope, and are listed in the order they began, each with its depth and parent index (`TimingSpan`). A frame's CPU
timeline runs from the start of its `render()` to the start of the next one, so the application's own work is part of
it:

| Span | What it covers |
|------|----------------|
| Frame rate limit | `FrameLimiter`'s wait ([frame-pacing.md](frame-pacing.md)) |
| Input | Window events and the camera |
| Begin frame | `FrameScheduler::beginFrame` (Wait for GPU: the frame slot's previous frame), uploads |
| Volume surfaces | `AssetManager::updateVolumeSurfaces`: volume meshes, batch swaps and extraction jobs |
| Model and texture levels | `AssetManager::updateLevels`: which [mip levels](resources.md#texture-residency) textures and [levels of detail](resources.md#geometry-residency) models should have (Asset residency), changes of them under way, uploads of finished levels of detail and jobs for further ones |
| Compute | Recording and submitting the compute pass |
| Rendering | Poses ([rigs](rendering.md#skinned-rigs) taking new ones), Acquire, Views (ImGui layout of the views), Record offscreen (Light hierarchy when ray tracing; Light tiles, only for views reading them; Record views), Record swapchain, Present; Minimized or Detached windows instead while the main window is minimized |
| New frame | ImGui's next frame, clearing the frame's lights and render requests |
| Release resources | Resources the application released |
| Application | Everything until the next `render()`, with the application's own spans nested in it |

A span marked `wait` is time blocked rather than working: the frame rate cap, the GPU freeing a frame slot, swapchain
acquire and present, waiting for events while minimized, and Wait to free memory, in whichever span
[runs out of it](resources.md#running-out-of-memory). `cpu.waitMilliseconds` adds them up (a wait inside
another wait counts once, `waitMilliseconds`), so `workMilliseconds()` separates a frame limited by pacing or by the
GPU from one limited by CPU work. An application times its own work with a `CpuProfileScope` between `render()`
calls; a span still open when `render()` starts is closed there.

Span names are not copied: pass string literals.

## GPU spans

A GPU span is a pair of timestamp queries written into a command buffer: `GpuProfileScope(commandBuffer, name)` around
the commands, in any code that records into an engine command buffer (`CommandBuffer::setProfiler` attaches the
profiler; buffers without one record no timestamps). The scope also labels its commands as a `VK_EXT_debug_utils`
region, with or without a profiler ([Debug labels and names](#debug-labels-and-names)). The top-level spans are one per
command buffer, Compute (Particles), Offscreen and Swapchain, with the passes nested in them: Uploads, Skinning (only
in a frame that skins [a rig](rendering.md#skinned-rigs)), Shadow maps (raster only; one Point light shadow map per
cube, all six faces, then one Spot light shadow map per map drawn), Ray tracing setup (Skinned BLAS (only in
a frame that refits one), Foliage, Acceleration structures, with Static shadow BLAS in it in the frames that rebuild
it), Light tiles (only for views reading them), one View per rendered view (Particle sort, Directional shadow maps
(raster only), Mouse picking, Outline mask, Ray tracing (Trace), Velocity (a view that wants velocity and has no
G-buffer), G-buffer (only for a view with one), Scene (Deferred lighting for a deferred view; without fog also Particles
and Overlays), Velocity (a view with a G-buffer), Fog and Fogged scene (only for a view with fog: its compute passes,
then Fog apply, Particles and Overlays), Post (Exposure when automatic, Temporal when TAA is on, Bloom when enabled,
Tonemap, or Velocity debug, G-buffer debug or Light tile debug in its place)) and ImGui.

- Spans go into the frame's list (`SpanList` in `TimingSpans.h`), or into their command buffer's own when it is a
  `SecondaryCommandBuffer`, which [other threads](rendering.md#recording-views-on-several-threads) may be recording.
  `CommandBuffer::executeCommands` adds those to the frame's under the open span, so the list is the same either way.
  All threads take query pairs from one counter, so a span's pair does not follow from its place in the list.
- The begin timestamp is written at the top of the pipe and the end one once all earlier commands complete, so a span
  can include time the GPU was still finishing earlier work, and pipelined passes can overlap.
- `gpu.frameMilliseconds` is the time covered by at least one top-level span (`coveredMilliseconds`), so compute on
  another queue that overlaps the graphics work counts once. Starts are relative to the frame's earliest timestamp.
- Each frame-in-flight slot has its own query pool of `2 * maxGpuSpansPerFrame` queries, reset from the host when the
  slot's previous frame has finished (`Profiler::beginGpuFrame`, right after `FrameScheduler::beginFrame`). That call
  also names the slot, so a frame an exception ended before it has none: it is not published, and the frames after it
  stay in step with the scheduler's. One pool per slot keeps a reset from touching a pool another frame's commands
  still use. Spans beyond the limit in a frame are not timed. Results are read with availability, never waiting; a
  frame with an unwritten query reports no GPU spans.
- Deltas use the queue's timestamp period and valid bits, and survive the counter wrapping
  (`timestampDeltaMilliseconds`). Spans from the graphics and compute queues are placed on one timeline, which assumes
  the queues share a timestamp counter, as they do on desktop drivers; Vulkan does not guarantee it.
- GPU timing needs `timestampComputeAndGraphics`, nonzero timestamp valid bits on the graphics and compute queue
  families, and the `hostQueryReset` feature, which `PhysicalDevice` enables when the device has it (it is not a
  selection requirement). Without them `gpu.available` is false and no queries are created.

## Commands, resources and memory

- `commands` counts what the engine recorded into its own command buffers: draws, instances, dispatches and ray
  traces, counted by `CommandBuffer` as they are recorded and added to the frame when a recording ends (a secondary
  buffer's when it is executed). Triangles follow the bound graphics pipeline's topology (`trianglesPerInstance` in
  `DrawTriangles.h`; `GraphicsPipeline::bind` sets it), so point and line draws add none. An indirect draw
  (`drawIndirect`, the particle systems') counts as a draw with no instances or triangles, since its counts are on the
  GPU. ImGui records into the swapchain buffer directly and is not counted.
- `resources` counts the live `DeviceObject`s of each `ResourceKind` (textures, models, meshes, render objects,
  materials, lights, volume surfaces; the engine's own included). A kind is passed to the `DeviceObject` constructor;
  `LogicalDevice` counts objects as they register and unregister, so a shut-down object no longer counts.
- `memory` is the process's device-local and other heap usage and budget from `VK_EXT_memory_budget`, enabled when the
  device has it; without it usage is 0 and the budgets are the heap sizes. `engineUsedBytes`, `engineReservedBytes`
  and `allocationCount` are the engine's own [device memory](resources.md#device-memory) (ImGui's and the driver's is
  not counted), and `maxAllocationCount` is the device's limit. `engineDeviceLocalBytes` is the device-local part of
  the reserved bytes. `effectiveBudgetBytes` and `pressure` are the [budget](resources.md#the-budget) the engine works
  to and how close use is to it. All are of the query at the end of the frame (`LogicalDevice::updateMemoryUsage`,
  [the budget](resources.md#the-budget)), which the rest of the engine reads too.
  `textureResidentBytes` and `textureFullBytes` are the texels of the 2D textures'
  [resident levels](resources.md#resident-levels) and of all their levels, counted when a texture changes,
  `textureCompressedBytes` is the part of the first that is [compressed](resources.md#texture-compression), and
  `geometryResidentBytes` and `geometryFullBytes` are the same for models, acceleration structures included
  ([Geometry residency](resources.md#geometry-residency)). `textureSpareBytes` is what is free in the blocks only these
  textures and models share.
- `residency` is what the [residency manager](resources.md#texture-residency) did: textures and models that began to
  gain and lose levels in the frame and the bytes asked for, and, of its last look at all of them, those a view shows
  with fewer levels than it demands, the most levels one lacks, and the levels withheld from all. `coarserObjects` is how
  many objects the last frame drew coarser than chosen.
- `pendingUploadBytes` is the mesh and texture data still queued in the `UploadQueue`.

All are read at the end of the frame's `render()`.

## Debug labels and names

A capture in RenderDoc or Nsight reads in the engine's vocabulary.

- `Instance` enables `VK_EXT_debug_utils` whenever it offers it, not only with validation layers, since capture tools
  inject it and the loader implements it; `debugUtilsEnabled()` reports it and the `LogicalDevice` is told. Without it
  everything below does nothing.
- Every `GpuProfileScope` also opens a debug region (`CommandBuffer::beginDebugLabel`) with its span name, so a capture
  shows the same pass tree as `FrameStatistics`.
- Named: the graphics, compute and present queues, the frame command buffers ("Offscreen 0", "Swapchain 1", "View 0
  1", ...), and each `PipelineType` pipeline and its layout (`pipelineTypeName`, the enumerator's spelling).
- `LogicalDevice::setObjectName` names any other handle. Call it once at creation, never per frame.

## Cost

A frame times about twenty CPU spans and fifteen GPU spans (plus one per point or spot shadow map), reads one memory
budget query and copies the record when it is published; after the first frames nothing allocates. The pure arithmetic
(span nesting and lists, the covered and wait totals, timestamp deltas, triangles per draw) is header-only and checked
by the `frameStatistics` and `viewRecording` headless tests.
