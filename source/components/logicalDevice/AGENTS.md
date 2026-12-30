# AGENTS.md - Logical device

Agents load this file when they read a file in `source/components/logicalDevice/`. It holds what a change here must
keep. The full notes are in [docs/architecture/resources.md](../../../docs/architecture/resources.md).

- `DeferredDestructionQueue` destroys a retired resource once the frame timeline shows the last frame that could use
  it has finished, so destroying a resource never idles the device. Device-idle waits remain only for teardown,
  swapchain rebuilds and `SingleUseCommandBuffer`; don't add one elsewhere. The one other wait, for the frames already
  submitted, is `allocateMemory`'s when the driver is out of memory; it never waits for the frame being recorded.
- A memory reclaimer (`addMemoryReclaimer`) retires resources, or frees them (`destroyRetiredBetweenFrames`), on the
  frame thread between frames, asks for memory with `MemoryRecovery::none` only, and must run out of things to give:
  it is called again as long as it finds some. Its owner removes it on shutdown. `retireFromPreviousFrame` takes only
  what the frame being recorded has not used.
- The driver's memory budget is queried by `updateMemoryUsage`: at the end of a frame, and where a load, a preload or
  what a load displaces depends on what others took since. It takes some microseconds, so elsewhere, and in anything
  that runs per frame, read `getMemoryUsage` or `getMemoryRoom`.
- A caller with something to fall back on asks with `MemoryRecovery::none`, which never waits. Work that goes without
  asks again only when its `MemoryRetry` is due. Catch running out by `isOutOfMemory`, which covers all three errors.
- Block grouping, sizes, dedicated allocations, the idle cap and alignment are specified in the Device memory section
  of `resources.md`; change that section with them.
- A `PooledMemory` is declared before the buffer or image bound to it and both are retired as one item, so the
  resource is destroyed first and its range is reused only after the last frame that could use it.
- Only `DeviceMemoryAllocator` calls `vkAllocateMemory` or `vkMapMemory`. `MemorySuballocator`,
  `MemoryBudget`, `MemoryReclaimer`, `MemoryRetry` and `MemoryShortage` stay free of Vulkan.
- `vk::raii` owns every handle; don't destroy one manually.
- A `DeviceObject` constructed with a `ResourceKind` is counted while registered; that count is
  `FrameStatistics::resources`. A new kind goes before or replaces the last one, which `resourceKindCount` follows,
  and needs a field there and a line in `Profiler.cpp`.
- The device is destroyed at the end of `VulkanEngine`'s destructor even when the application still holds a texture, a
  subsystem or any other resource the engine handed out. A class that owns Vulkan objects and can be handed out
  derives from `DeviceObject` and destroys them in `destroyVulkanObjects()`; its destructor retires only while
  `m_logicalDevice` is set; a call that needs the GPU starts with `requireActive`. A class that only a subsystem owns
  is reset by that subsystem. Nothing may be retired after `LogicalDevice::shutdown()`. The order and the
  inert-after-shutdown contract are in the Shutdown section of `resources.md`. `shutdown()` is private; a new caller
  (the engine, the device or an owner shutting a child down) is a `friend` of `DeviceObject`. After it only plain CPU
  getters work; descriptor and GPU-resource getters must not be called.
