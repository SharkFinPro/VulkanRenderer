# AGENTS.md - Upload queue

Agents load this file when they read a file in `source/components/uploadQueue/`. It holds what a change here must
keep. How the queue records, budgets and marks meshes ready is in the Mesh and upload queue section of
[docs/architecture/resources.md](../../../docs/architecture/resources.md).

- The queue is frame-thread only.
- Ordering and budget decisions live in the header-only `source/utilities/UploadSchedule.h` (headless test
  `uploadSchedule`); keep them there, not in the recording code.
- A large upload goes in parts (`nextUploadPart` there): every request but the last has `completes` false, so its owner
  is not ready before all of them were recorded.
- One barrier after the copies and one after the BLAS builds, not one per request.
- `UploadQueue` is a `DeviceObject`: shutdown drops the pending requests and their staging buffers.
- Staging and scratch buffers and their memory are retired through the deferred destruction queue in the frame they
  were recorded, never destroyed in place.
