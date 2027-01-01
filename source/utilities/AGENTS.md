# AGENTS.md - Utilities

Agents load this file when they read a file in `source/utilities/`. It holds what a change here must keep, and is
the home of the utility semantics below.

- Utilities depend on nothing engine-specific. Several compile straight into headless tests without the engine:
  `Frustum.cpp` (`cullingMath`), `FrameLimiter.cpp` (`frameLimiter`), `JobPool.cpp` (`jobPool`), `ComputeDispatch.h`
  (`computeDispatch`), `UploadSchedule.h` (`uploadSchedule`), `TextureSlots.h` (`textureSlots`),
  `LodSelection.h` (`lodSelection`). Keep those free of Vulkan and engine includes.
- `requireArgument` (`RequireArgument.h`, engine independent) is the null check of public calls. It builds its message
  only when it throws, so it is free to use on per-frame paths.
- `EventSystem` is header-only with typed listener tuples (e.g. `FramebufferResizeEvent`). Listeners may add or
  remove listeners during emission: removals take effect immediately, additions from the next emission.
- `Buffers` and `Images` are the low-level VkBuffer/VkImage helpers. Both bind to a
  `PooledMemory` range (rules in [resources.md](../../docs/architecture/resources.md)).
- Mapped memory from `Buffers::createBuffer` is never read; what the CPU reads back uses `createReadbackBuffer`.
- `Bounds` (`AABB`, `transformAABB`) and `Frustum` (planes from a [0, 1]-depth view-projection) are the culling math.
  The box and sphere tests are conservative: they may keep an invisible object, never drop a visible one.
- `FrameLimiter` keeps its deadline math separate from the clock, so it is tested with a fake clock. Sleep then
  spin, drift-free, resync after a stall ([frame-pacing.md](../../docs/architecture/frame-pacing.md)).
- `JobPool` runs CPU work on fixed `std::thread` workers: a priority queue, FIFO within a priority; a
  `CancellationToken` is checked before a job starts; a throwing job is caught, counted and reported; the destructor
  finishes running jobs and discards queued ones; an idle pool blocks, so it costs nothing per frame. Submit many jobs a frame as one batch (`PrioritizedJob`).
- `parallelFor` (`ParallelFor.h`, same test) splits work a thread waits for. The caller takes part, so it never depends on
  a free worker; helpers go back to the queue every 2 ms, so jobs of a higher priority are not held up. `work` must
  not throw. Every call allocates (shared state and a job per helper), so it is not for per-draw paths, nor for
  per-frame ones with little work. A helper that cannot be submitted is done without, never thrown for: those already
  queued point at the caller's `work`.
- `parallelRanges` (`ParallelRanges.h`, same test) is `parallelFor` over pieces of at most `grain` indices, at the
  highest priority, for loops a frame waits for. Without a pool, or for a single piece, it calls `work` once on the
  caller and allocates nothing, so a per-frame caller picks a grain above which the split pays for `parallelFor`'s
  allocations. It catches what a piece throws and throws the first again after all have run. Pieces must not write the
  same data.
- `Hash64.h` is XXH64, for data on disk (`derivedDataCache` check): its results must never change.
- `CompletionQueue` is the only route from a job to the GPU: jobs push results from any thread, the frame thread
  drains them at one known point per frame, and nothing a job produces is handed to Vulkan anywhere else. The exception
  is [recording a frame's views](../../docs/architecture/rendering.md#recording-views-on-several-threads), which the
  frame thread waits for.
