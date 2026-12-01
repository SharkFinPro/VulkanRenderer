# Resources and GPU memory

The root `AGENTS.md` summarizes this topic and links here. Read this file before changing the code it describes,
and update it in the same change when that behavior moves. It covers `AssetManager`, materials, descriptor
allocation, `Mesh` and the upload queue, pooled memory and deferred destruction.

## AssetManager

- `AssetManager` loads and owns textures (`Texture2D/Texture2DArray/3D/Cubemap/Glyph`), models, `RenderObject`s,
  fonts (`Font`), smoke systems, clouds and volume surfaces ([volume-surfaces.md](volume-surfaces.md)). It manages
  descriptor set layouts and a pooled descriptor allocator.
- A `Model` comes from a file via Assimp (`importModel` in `ModelImport.h`, engine-independent and covered by the
  `modelImport` check), which merges every mesh of the file into one vertex and index array, so a model stays one draw
  and one BLAS. Only triangle faces are kept, a missing texture coordinate is zero, a missing normal is up, and a
  file with no meshes or no triangles throws `std::runtime_error`. A model also comes from
  `AssetManager::createModel` with vertices and triangle indices held in memory (validated, `std::invalid_argument`
  otherwise), with the same buffers and BLAS as a loaded one.
  `Model::getBounds` gives a model's local-space bounds.
- A `RenderObject` is a model, a transform and a shared `Material`; it has no uniform buffer or descriptor set of its
  own.
- A `Material` holds a texture and specular map with the descriptor set that binds them. `AssetManager` keeps one per
  (texture, specular map) pair (weakly, so it lives as long as a render object uses it), and draws bind a material's
  set only when it changes.

## Release and deferred destruction

- `LogicalDevice` owns a `DeferredDestructionQueue`: resources the GPU may still use (released assets, and uniform
  buffers, lights, clouds, smoke systems and render objects dropped by their owner) are `retire`d to it and destroyed
  once the frame timeline shows the last frame that could use them has finished, so destroying a resource never
  idles the device.
- Device-idle waits remain only for teardown, swapchain and scene-view resizes, and `SingleUseCommandBuffer`.
- `AssetManager::release()` takes a render object, model or texture and retires it at the end of a frame once nothing
  else holds it; its descriptor sets go back to their pool.

## Descriptor allocation

- Sets for assets come from a `DescriptorAllocator` (pools created with `eFreeDescriptorSet`, a new one only when none
  has room, emptied pools reused).
- A `DescriptorSet` built from it hands its sets back through the deferred-destruction queue, so a frame in flight can
  still bind them, and a render object dropped without `release` is safe too.
- Pools of engine-lifetime owners (renderer, lighting, pipelines) are plain pools.

## Mesh and the upload queue

- `Mesh` (`AssetManager::createMesh`, `release(std::shared_ptr<Mesh>)`) is the non-blocking alternative to `Model`:
  an arbitrary vertex format (`MeshCreateInfo`: bytes, stride, position offset, triangle indices, optional BLAS), no
  CPU copy kept. `Model` keeps the synchronous path (CPU arrays, BLAS built and waited for at creation).
- Creation allocates device-local buffers from the device's memory pool and enqueues one request on the
  `UploadQueue` (owned by `VulkanEngine`, created before `AssetManager`, frame thread only): a host-visible staging
  buffer filled at creation, the copies, and an optional BLAS build with its scratch buffer.
- `RenderingManager` records the queue at the very start of the offscreen command buffer, oldest requests first up to
  `EngineConfig::Rendering::uploadBytesPerFrame` (an upload over the budget goes alone in a frame of its own; ordering
  and budget rules are the header-only `UploadSchedule`, headless test `uploadSchedule`), with one barrier after the
  copies and one after the BLAS builds. A request whose `Mesh` is already gone is dropped.
- Staging and scratch buffers are retired through the deferred destruction queue in the frame they were recorded.
- `VulkanEngine::render()` calls `UploadQueue::beginFrame()` after the frame scheduler's, which marks the previous
  frame's meshes ready, so a mesh is ready (`isReady()`) from the frame after its copies were recorded. `Mesh::draw`
  on a mesh that is not ready is skipped, not an error. Frames that skip the offscreen pass record nothing, so
  uploads wait.

## Pooled memory

- `utilities/Buffers` and `utilities/Images` are the low-level VkBuffer/VkImage helpers.
- `Buffers::createPooledBuffer` binds a buffer to a `PooledMemory` block from `LogicalDevice::allocatePooledMemory`
  (sizes rounded up to a quarter octave, at least 4 KB; blocks over 16 MB are exact and never pooled).
- Destroying the block returns it to a pool keyed by memory type, size and device-address flag, capped at 256 MB of
  idle blocks (other idle blocks are evicted in key order to make room, and an out-of-device-memory allocation frees
  them all and retries once), and a host-visible block keeps its mapping across reuse.
- Declare the `PooledMemory` before the buffer bound to it and retire both together, so the buffer is destroyed first
  and the block is reused only after the last frame that could use it. `Mesh` (vertex, index, BLAS, scratch) and
  `UploadQueue` (staging) use it.
