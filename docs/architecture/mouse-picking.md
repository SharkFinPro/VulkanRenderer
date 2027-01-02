# Mouse picking

The root `AGENTS.md` summarizes this topic and links here. Read this file before changing the code it describes,
and update it in the same change when that behavior moves. The pick request bookkeeping is the header-only
`PickRequests` (headless test `pickRequests`).

## How a pick is made

- `MousePicker` draws each pickable object's 1-based id (the object table entry's `pickId`), `gl_PrimitiveID` and
  depth into an `R32G32B32A32Uint` identifier buffer and reads back the one pixel under the cursor, rather than
  casting a ray query.
- The copy is recorded into the frame's command buffer and read once that frame-in-flight slot comes around again,
  so it never waits on the GPU and results arrive up to the frames in flight late (`canMousePick` describes the
  latest frame).
- A submission records its id, object table slot and flag (`PickList.h`, headless test `objectSubmission`), and takes
  no share of the object (retained batches, whose ids come first, do:
  [submitting objects](rendering.md#submitting-objects)). What a pick can be reported as is the volume surfaces and
  the render objects the pick lists draw, those that may cover the pixel under the cursor
  (`Renderer3D::addPickCandidates`); the picker owns these, with the frame's readback, so one released after its frame
  is still reported.
- Its lists hold only what may cover the pixel under the cursor (culled against the frustum of the 3x3 pixels around
  it), and nothing while the cursor is not over the scene. Those few objects are drawn whole, never at a coarser
  [level of detail](rendering.md#levels-of-detail), so `PickResult::triangleIndex` numbers the model's own triangles,
  those of `Model::getIndices`, whenever the GPU holds the model itself, which it does unless memory is short
  ([geometry residency](resources.md#geometry-residency)).
  Where it does not, the number is of the finest level there is, and `PickResult::level` is that level instead of 0
  (`pickedLevel`). It is not turned into one of the model's own: simplifying keeps no such relation. An application that
  uses the number checks `level`, or pins the models it needs it of. The skin of a rig is picked at the level it is
  drawn at, the only one it is posed for, and cannot be pinned.
- It works with ray tracing off or unsupported and matches what was rasterized, to within a level of detail's error (a
  ray query could be added later as an alternative backend).
- The picking pass draws only the submissions whose view mask includes the picking view, so an object hidden from a view
  cannot be picked in it ([rendering.md](rendering.md#view-masks)).
- Alpha-cutout objects (`texturedPlane`, and an `object` submission with an
  [alpha cutoff](rendering.md#alpha-cutout)) draw with the `mousePickingAlphaTested` pipeline so transparent texels
  aren't pickable, at the coordinates the [texture transform](rendering.md#texture-transform) gives, so picking
  follows a moved or scrolled texture.
- The cursor comes from `ImGui::GetIO().MousePos`, an absolute screen coordinate once viewports are enabled, rather
  than the main window's own cursor position. It is compared against an equally absolute viewport position
  `RenderingManager` sets, then the offset is scaled by the picking image's extent over the size the image is
  displayed at, since window coordinates aren't pixels on high-density displays and a view may be
  [rendered below its shown size](rendering.md#render-resolution).

A [two-sided object](rendering.md#two-sided-objects) is picked from both sides, and so is any `texturedPlane`; any
other is picked only where its front faces draw.

## Results

- `Renderer3D::getPickResult()` returns a `PickResult` (object, triangle index, world position unprojected from the
  depth with the picking pass's own matrices, depth), or `nullopt` over empty space, off or under a covered scene,
  or once the object is destroyed.
- `renderObject(..., &flag)` still sets a bool; `renderPickableObject` makes an object pickable without one. For volume
  surfaces a non-null flag makes them pickable, and `PickResult::volumeSurface` is set instead of `renderObject`
  ([volume-surfaces.md](volume-surfaces.md)).
- A rigged object is reported as itself, `PickResult::riggedObject`, never as a part. The parts have an id each and
  share the submission's flag, so any of them sets it, and `triangleIndex` is within one part. A candidate holds the rig
  with the part, so one released after its frame is still reported.

## Pick modes and requests

- `MousePicker::setPickMode(PickMode::onRequest)` stops the per-frame picking: with no request active, submissions
  record no pick entry and get pick id 0 (flags are cleared), and the frame skips the picking pass and its readback
  (the pass leaves its images in their attachment layouts, so a skipped frame needs no transition); `canMousePick`
  is still refreshed.
- `requestPick(callback)` takes a pick in the first frame whose submissions are made after the `render()` following
  the call (pending requests become active when `clearObjectsToMousePick` runs at the end of each frame, so a request
  carries over frames that never reach the readback or are never submitted) and calls the callback once from
  `resolveReadback`, inside `render()`, with the `PickResult` or `nullopt` (empty space, cursor off the scene, nothing
  pickable, a frame that could not pick).
- An idle [on request view](rendering.md#rendering-on-request) under the cursor renders to take an active request; with
  the cursor over none, the request waits for a frame that renders one. Continuous flags and `getPickResult()` update
  only in frames a view renders.
- Requests work in both modes, and only pickable submissions count (`renderPickableObject` or a non-null flag for
  render objects, a non-null flag for volume surfaces).
- In `onRequest` mode flags and `getPickResult()` only update for frames that picked, so the callback is the way to
  read a result (`getPickResult()` and the flags are meaningful only in the application iteration right after the
  resolving `render()`).
- A request made inside a callback is active for the very next frame, and callbacks still queued at teardown or
  shutdown are dropped without firing, so an application waiting on a pick gets none (one capturing a `shared_ptr` back
  to the engine would leak).
