# AGENTS.md - Upload queue

Agents load this file when they read a file in `source/components/uploadQueue/`. It holds what a change here must
keep. How the queue records, budgets and marks owners ready is in the Mesh and upload queue section of
[docs/architecture/resources.md](../../../docs/architecture/resources.md).

- The queue is frame-thread only.
- Ordering and budget decisions live in the header-only `source/utilities/UploadSchedule.h` (headless test
  `uploadSchedule`); keep them there, not in the recording code.
- A large upload goes in parts (`nextUploadPart` there): every request but the last has `completes` false, so its owner
  is not ready before all of them were submitted.
- One barrier after the copies, one after the BLAS builds and, with images, one before the copies, not one per request.
- The parts of an image's upload share one `UploadState` and are enqueued in order: the first moves the image out of
  undefined, the last (`completes`) makes it readable. `UploadRecorder` is the only place that records either.
- `UploadQueue` is a `DeviceObject`: shutdown drops the pending requests and their staging buffers.
- Staging and scratch buffers and their memory are retired through the deferred destruction queue in the frame they
  were submitted, never destroyed in place.
- Recording settles nothing: what it did counts only once `submitted()` is called, and is recorded again otherwise.
