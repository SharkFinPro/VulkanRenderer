# AGENTS.md - Upload queue

Agents load this file when they read a file in `source/components/uploadQueue/`. It holds what a change here must
keep. The full notes are in the Mesh and upload queue section of
[docs/architecture/resources.md](../../../docs/architecture/resources.md).

- The queue is frame-thread only, owned by `VulkanEngine` and created before `AssetManager`.
- It is recorded at the very start of the offscreen command buffer, oldest first, within
  `EngineConfig::Rendering::uploadBytesPerFrame`; an upload over the budget goes alone in a frame of its own. The
  ordering and budget rules live in the header-only `source/utilities/UploadSchedule.h` (headless test
  `uploadSchedule`); keep decisions there.
- One barrier after the copies and one after the BLAS builds, not one per request.
- Staging and scratch buffers are pooled memory, retired through the deferred destruction queue in the frame they
  were recorded. A request whose `Mesh` is gone is dropped.
- `beginFrame()` runs after the frame scheduler's and marks the previous frame's meshes ready. Frames that skip the
  offscreen pass record nothing, so uploads wait.
