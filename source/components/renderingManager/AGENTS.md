# AGENTS.md - Rendering

Full notes: [rendering.md](../../../docs/architecture/rendering.md),
[mouse-picking.md](../../../docs/architecture/mouse-picking.md),
[frame-pacing.md](../../../docs/architecture/frame-pacing.md),
[lighting-and-shadows.md](../../../docs/architecture/lighting-and-shadows.md),
[volume-surfaces.md](../../../docs/architecture/volume-surfaces.md),
[imgui-and-windows.md](../../../docs/architecture/imgui-and-windows.md).

- Every pass that draws render objects reads them from the scene set (set 0). Per-object data belongs in
  `ObjectData`, changed in `ObjectTable.h` and `shaders/common/SceneData.glsl` together; no pass gets a per-object
  buffer or descriptor set of its own.
- `Renderer3D::updateSceneData` writes the object table and draw slots once per frame, for all views, before the
  first pass: nothing may grow or swap a buffer once commands using the set are recorded.
- `parallelRanges` loops (`writeSubmissionSlot`) write only their own slot and its object; shared or ordered work
  follows.
- A slot's data, and a traced object's, are recomputed only when changed: inputs beyond the
  object's setters go in `SlotState` (or `SlotFrame`, with no mark), `TracedState` or `Input::always`. Traced changes
  must reach `TracedInputs`; what kept lists hold of a slot is `SlotContent` (another box or view mask marks it,
  `getSlotMarks`), of a light `ShadowListKey`; another box or scene entry marks `SlotBlocks`. Only
  `KeptShadowLists` writes the front draw slots.
- Views share the per-frame buffers, so a camera-dependent uniform is written per view by command
  (`Renderer3D::recordViewUniforms`, `UniformBuffer::recordUpdate`), never from the host while recording; any other
  host write into a per-frame buffer during recording happens once per frame. Never rewrite a descriptor set
  bound in the command buffer being recorded; per-view sets belong to the view's `RenderTarget`. The particle sort
  (`ParticlePipeline::recordSort`) is per view the same way.
- Threads may run `recordView` at once, a view each, so it changes only its view's state; what views share, pipelines
  made on first use too, is made in `prepareViewRecording`
  ([rendering.md](../../../docs/architecture/rendering.md#recording-views-on-several-threads)).
- Per-frame GPU buffers are per frame in flight, grow-only and retired through the deferred destruction queue when
  replaced. Only the current frame's descriptor set is rewritten (`DescriptorSet::updateDescriptorSet`).
- A new draw list keeps equal keys adjacent (one `DrawRun` per key) and is culled against its view.
  Scene-pass culling is opt-in: only pipelines listed in `cullsByBounds` (`Renderer3D.cpp`) are culled,
  never one that displaces or emits geometry (curtains, snake, crosses). A kept
  order's keys must mark their slot (`markSlot` and `noteMarked`) or reach `PipelineOrder`.
- Per-view lists (pipelines, volume surfaces, outlines, particles, lines) and picking lists filter by the
  submissions' view masks. Shadow lists go by the light's mask (`shadowsLight`); raster and traced shadows agree.
- An object has one level of detail per frame, chosen in `selectLevels` for every view, pass and shadow map: a pass that
  drew another would z-fight or shadow itself. Picking and displacing pipelines draw level 0, and rays meet it
  ([rendering.md](../../../docs/architecture/rendering.md#levels-of-detail)).
- Draws within a pass are not in submission order; a sorted pipeline that blends cannot rely on it.
- Under ray tracing, anything drawn after the composite that tests depth must be covered by
  `Renderer3D::viewOnlyDrawsTestDepth`, or it tests against no depth.
- All frame synchronization goes through `FrameScheduler`: one timeline semaphore; binary semaphores only for WSI
  acquire/present. Barriers go through `CommandBuffer::pipelineBarrier`.
- Mouse picking never waits on the GPU. Keep pick request bookkeeping in `PickRequests.h`, draw runs in
  `DrawRun.cpp` and `DrawOrder.h` and the static shadow BLAS's casters in `StaticShadowSet.h`, free of Vulkan and
  headless tested.
- A rig's part (`isRigPart`) never reaches the application: report `getRiggedObject`.
- What shows rigs outside a view must reach `gatherRigVisibility`.
- Read submission lists only after `SubmittedObjects::finish`, which may move slots and pick ids.
- What traced views ask of objects is a bit in `TraceFeatures.h` and `TracedSummary`, not a loop.
- `RenderingManager`, `Renderer2D`, `Renderer3D`, `MousePicker` and `FrameScheduler` are `DeviceObject`s; a new class
  with Vulkan objects that `RenderingManager` or `Renderer3D` hands out must be too, and a `Renderer3D`
  member with them goes in its `destroyVulkanObjects()` in reverse order of creation.
- A view's rect, overlay and cursor are in ImGui units; offscreen images in framebuffer pixels.
- A new pass gets a `GpuProfileScope` in its command buffer and a new CPU
  stage a `CpuProfileScope` (`wait` when it blocks); span names are string literals, listed in
  [profiling.md](../../../docs/architecture/profiling.md).
- Scene-pass pipelines draw into `sceneColorFormat` (the `GraphicsPipelineOptions` default) and post passes into the
  formats of `RenderTargetFormats.h` (bloom's images into `PhysicalDevice::getBloomFormat()`); a new post pass goes in
  `PostPass` and `buildPostChain` (`PostChain.h`) before `tonemap`.
- Object pipeline settings come per submission (`PipelineParameters.h`), never from state the renderer keeps or from
  windows it opens. A push block (`Renderer3DPushConstants.h`) matches its shader's
  ([rendering.md](../../../docs/architecture/rendering.md#pipeline-parameters)).
- A view's bloom images exist only while `bloomActive` (enabled, intensity above 0), set by
  `RenderTarget::setBloomWanted` in `collectRenderedViews`; the post chain is built from whether the target holds them,
  never from the live settings.
- A view's fog (`FogTarget`) follows `fogActive` as collected (`setFogWanted`, after the velocity images whose depth
  it reads; `RenderInfo::fogSet`, as is `directionalShadows`), and a traced frame shadows it with rays
  ([rendering.md](../../../docs/architecture/rendering.md#volumetric-fog)).
- A view's G-buffer images (`GBufferTarget`) exist only while `gbufferWanted` or ray queries read them, set by
  `setGBufferWanted` after the velocity images. Its pass precedes the scene pass and the velocity pass follows it, so
  nothing before the velocity pass reads velocity or (but the lighting) depth. Recording follows `RenderInfo::gbuffer`,
  and [deferred shading](../../../docs/architecture/rendering.md#deferred-shading) `RenderInfo::deferred`. Change how a
  forward shader gets albedo, specular color or normal in the include the G-buffer shader shares
  ([rendering.md](../../../docs/architecture/rendering.md#g-buffer)).
- A view's velocity images (`VelocityTarget`) exist only while `velocityWanted`, set by
  `RenderTarget::setVelocityWanted` in `collectRenderedViews`; recording follows the collected decision
  (`RenderInfo::velocity`, `RenderTarget::getDebugView`), never the live settings. A new opaque pipeline drawn in the
  scene pass gets a velocity variant (`velocityPipelineFor`). For previous transforms and a variant's declarations see
  [rendering.md](../../../docs/architecture/rendering.md#velocity-buffer); never grow `ObjectData` for them.
- A view's temporal anti-aliasing (`TemporalTarget`, `Temporal.h`) exists only while `taaActive`, set by
  `RenderTarget::setTemporalWanted` in `collectRenderedViews`, and the chain and the jitter follow that collected
  decision. Everything that rasterizes or traces into the scene color uses `RenderInfo::getJitteredProjectionMatrix()`;
  culling, picking, the cascades' fit and the velocity view-projections use the unjittered `getProjectionMatrix()`, or
  they drift. A new user of the projection picks on purpose
  ([rendering.md](../../../docs/architecture/rendering.md#temporal-anti-aliasing)).
- A view's post processing (`PostProcessSettings`) costs nothing unused: manual exposure records no pass, barrier or
  buffer write.
