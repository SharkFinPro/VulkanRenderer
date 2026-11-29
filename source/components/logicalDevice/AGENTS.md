# AGENTS.md - Logical device

Agents load this file when they read a file in `source/components/logicalDevice/`. It holds what a change here must
keep. The full notes are in [docs/architecture/resources.md](../../../docs/architecture/resources.md).

- `DeferredDestructionQueue` destroys a retired resource once the frame timeline shows the last frame that could use
  it has finished, so destroying a resource never idles the device. Device-idle waits remain only for teardown,
  swapchain and scene-view resizes, and `SingleUseCommandBuffer`; don't add one elsewhere.
- Pool sizing, keying, the idle cap and eviction are specified in the Pooled memory section of `resources.md`;
  change that section with them.
- A `PooledMemory` is declared before the buffer bound to it and both are retired together, so the buffer is
  destroyed first and the block is reused only after the last frame that could use it.
- `vk::raii` owns every handle; don't destroy one manually.
