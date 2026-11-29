# AGENTS.md - Logical device

Agents load this file when they read a file in `source/components/logicalDevice/`. It holds what a change here must
keep. The full notes are in [docs/architecture/resources.md](../../../docs/architecture/resources.md).

- `DeferredDestructionQueue` destroys a retired resource once the frame timeline shows the last frame that could use
  it has finished, so destroying a resource never idles the device. Device-idle waits remain only for teardown,
  swapchain and scene-view resizes, and `SingleUseCommandBuffer`; don't add one elsewhere.
- `allocatePooledMemory` rounds sizes up to a quarter octave (at least 4 KB); blocks over 16 MB are exact and never
  pooled. Idle blocks are pooled by memory type, size and device-address flag (`PooledMemoryKey`), capped at 256 MB,
  evicted in key order, and all freed with one retry on out-of-device-memory. A host-visible block keeps its mapping.
- A `PooledMemory` is declared before the buffer bound to it and both are retired together, so the buffer is
  destroyed first and the block is reused only after the last frame that could use it.
- `vk::raii` owns every handle; don't destroy one manually.
