# Rendering

The root `AGENTS.md` summarizes this topic and links here. Read this file before changing the code it describes,
and update it in the same change when that behavior moves. Mouse picking has its own note,
[mouse-picking.md](mouse-picking.md); the present mode and frame rate cap are in [frame-pacing.md](frame-pacing.md).

## RenderingManager and views

- `RenderingManager` orchestrates per-frame work: one offscreen command buffer that renders every view into its own
  `RenderTarget` ([on several threads](#recording-views-on-several-threads) when that is faster), plus the swapchain
  pass. It delegates to `Renderer3D` (render objects grouped by `PipelineType`, shadow maps, mouse picking, grid,
  lines, smoke, foliage, clouds, optional ray tracing) and `Renderer2D`. `SwapChain` and `CommandBuffer`,
  `SecondaryCommandBuffer` and `SingleUseCommandBuffer` support it.
- A `View` (`View.h`) is one image of the scene from one camera. The application creates views with
  `RenderingManager::createView` and destroys them with `destroyView`, between frames; the engine creates none. An
  editor creates one per panel, a game one that fills the window. `ViewConfig` holds the name (unique among live views;
  the ImGui window title), the presentation, an optional `Camera` the engine drives, the projection, whether it draws
  [directional shadows](lighting-and-shadows.md#shadow-quality), whether it draws the grid while the renderer's own
  setting has one (`ViewConfig::drawsGrid`, `View::setDrawsGrid`) and whether `Renderer2D` draws over it. `ViewRules.h`
  holds the checks that need no Vulkan (headless test `viewRules`). At most 32 views are live at once. Each holds a
  slot, and `View::getViewMask()` is the `ViewMask` naming it alone, which limits a submission to chosen views ([View
  masks](#view-masks)).
- `ViewPresentation::application` places the image in a window of the application's
  ([below](#application-placed-views)).
- `ViewPresentation::imGuiWindow` is an ImGui window titled by the view's name, dockable
  (`ImGuiInstance::dockCenter(name)`) and detachable; with the dockspace off it floats. `mainWindow` fills the main
  window: the swapchain pass blits its display image before ImGui, its input comes from `!WantCaptureMouse` and its
  overlay is drawn on the background draw list. At most one view is `mainWindow`.
- `ImGui::Image` draws an `imGuiWindow` view's display image from a sampled-image set of the view's own target, laid
  out as the ImGui Vulkan backend lays out its texture sets (`RenderTargetLayouts::getImGuiImageDescriptorSetLayout`;
  the backend binds its own sampler), so views take nothing from ImGui's fixed pool (`EngineConfig::ImGui::maxTextures`)
  and any number can be live.
- Camera driving (`VulkanEngine::updateInput`): each distinct enabled `Camera` attached to a live view gets
  `processInput` once (movement while any attached view is focused, rotation while any is right-dragged) and
  `processScroll` once (while any is hovered), then its pose is copied into every attached view every frame. A view with
  no camera, or a disabled one, keeps the pose the application set with `View::setCameraParameters`. Movement keys
  come from the camera's `CameraKeyMap` (`Camera::setKeyMap`, GLFW key codes with optional required modifiers,
  defaulting to W/S/A/D, Space and Left Shift); an unbound action does nothing; headless test `cameraKeys`.
- Input state is per view: `isFocused()` gates camera movement, rotation follows a right-drag that started over the
  view (`isRightDragged()`; a right press there also focuses the window, since ImGui focuses on left presses only).
  `isHovered()` gates the mouse wheel and mouse picking, so scrolling another panel doesn't zoom the camera and a window
  covering the view doesn't pick through it.
- An invisible button (`##viewImage`) over the image takes left presses, so dragging over a detached view reaches the
  view instead of moving the window; items an application submits from the overlay may overlap it.
- `View::setOverlay` lets an application draw its own manipulators over the view each frame, right after the image is
  drawn (the image is recorded before the application's own GUI, so nothing else could otherwise land on top of it).
  `View::getRect` exposes where the image sits in ImGui screen coordinates for mapping the cursor onto it.
- With an ImGui window the offscreen images are sized in framebuffer pixels (the content region times the window's
  viewport `FramebufferScale`), while the rect, the overlay and the cursor stay in ImGui units. A `mainWindow` view is
  blitted straight to the swapchain, so its rect is the main viewport's position and size (not the swapchain extent,
  which is framebuffer pixels rather than the screen coordinates the rect and the cursor share).
- A view's images, descriptor sets and picking images live in its `RenderTarget`; the layouts and samplers they use
  are owned once by `RenderTargetLayouts`, so they do not depend on any view. `destroyView` hands the target to the
  deferred destruction queue, so the device is not idled. A resize does the same: a target that already has images is
  replaced by a new target at the new size and retired, while one that was never sized (a new view's first layout) is
  sized in place (`chooseViewTargetResize`). With no memory for both targets, the old one makes way before the new one
  is built ([Running out of memory](resources.md#running-out-of-memory)). With no memory for the new one alone, the
  target is left with no images and an extent of 0 x 0, `std::cerr` says so once, and the view is treated as one with no
  area: not rendered, nothing given to ImGui or the swapchain pass, no overlay. While it is laid out it tries again
  after 4 frames, then after waits that double up to 64 (`MemoryRetry`), each attempt without waiting for the GPU. An
  allocation for the images a setting adds (bloom, velocity, G-buffer, temporal, fog) still throws from `render()`. A
  target's images are created without a queue submission and transitioned from UNDEFINED by the frame that first
  renders them. A swapchain rebuild leaves the views' targets alone.
- A view with no area (a collapsed or zero-sized window) is not rendered. With no rendered view the frame still records
  the uploads and nothing else.

## Application placed views

- `View::drawImage` is called while the application builds its GUI, between `render()` calls, when the engine has not
  begun the frame: no target can be resized and the frame in flight is unknown. It therefore records the rect, the
  window's framebuffer scale and the input, runs the overlay, and submits the image with a placeholder `ImTextureID`
  (`viewImagePlaceholder(slot)`).
- `render()` then sizes the view (`layOutApplicationView`, after the other views' layout) and
  `resolveViewImagePlaceholders` puts the descriptor set into every draw command holding the placeholder, or gives the
  command the font atlas and no elements where there is no image: the view was destroyed, or had no memory. It searches
  all of ImGui's windows, so no draw list pointer is kept. Both happen in `renderGuiViews`, which every path that draws
  ImGui passes first; a frame that ends before it (minimized, swapchain out of date) never renders its ImGui data.
- A view not placed in the frame, or in a window whose `Begin` returned false, is hidden like a collapsed window view.
  One placed but scrolled out of sight still counts as shown.
- A window can hold several such views and items of the application's, so hover is the image button's and focus is the
  image being what was last pressed (`View::updatePlacedInput`), not the window's. The button lays nothing out.
- The image is rendered at most `maxImageDimension2D` a side, keeping its aspect ratio (`renderExtent`), and stretched
  to the asked size, as every view's is.

## Rendering on request

- A view with `ViewRendering::onRequest` renders in a frame only when `View::requestRender` frames remain or its target
  keeps no image of the shown size (`viewNeedsRender`): new, resized, images released or remade for another sample
  count, or a one-shot pick waits and the cursor is over it (`viewTakesPick`). Otherwise it records nothing: no passes,
  lights, shadow maps, draw lists or picking, and keeps its optional
  images. `getExtent` stays the shown image's size, so tell rendered frames by `getRenderedFrameCount`.
- Display images are per frame in flight, so `RenderTarget::keepImage` remembers the slot the last submitted frame
  rendered, and ImGui or the swapchain blit samples that slot until the view renders again. Frames of the other slots
  sample it too, so a later render into it can overlap an earlier frame's sampling: `postDestinationBarrier` waits for
  fragment shader work submitted before it on the graphics queue, which covers that.
- After a skipped frame (`viewRenderedAfterGap`) the view's motion and temporal history restart, as after
  `resetMotionHistory`, and automatic exposure measures afresh, so one requested frame is complete by itself (with no
  temporal anti-aliasing from earlier frames). What settles over frames (TAA, a shadow map fading in while other views
  render) needs more requested frames.
- Object and volume surface motion and foliage sway likewise show none over frames that rendered no view: the frame
  counter moves on every frame.

## Render resolution

A view is shown at one size and may be rendered at a lower one (`RenderResolution`: a `scale` of 0.25 to 1, or a
`targetHeight` of 64 to 16384 pixels, whose width follows the shown aspect ratio and which wins over the scale).
`ViewConfig::resolution` and `View::setRenderResolution` set it, `View::getExtent` is the rendered size and
`View::getShownExtent` the framebuffer size it is shown at. `renderExtent` (`RenderResolution.h`, headless test
`renderResolution`) never goes above the shown size in either dimension or below 1 x 1. `ImGui::Image` and the swapchain
blit stretch the display image with a linear sampler clamped to its edges. A change of the rendered size replaces the
target as a resize does, which resets the temporal history and the exposure; with a target height, dragging a window
replaces it only when the rendered width or height changes. `ViewRect` and the cursor stay in ImGui units. A view that
is not laid out (collapsed, a background tab, a minimized window) keeps its images, unless its resolution now asks for
another size than they have: they are then retired at once, and made again when it is next shown.

What is measured in pixels:

- Widths an application gives are pixels of the view as shown: outline widths, line widths and the point sizes of smoke
  and dots are multiplied by the rendered height over the shown one (`RenderInfo::pixelScale`). None goes below what a
  rendered pixel can show: an outline and a point are at least 1 rendered pixel, a line at least 1 or its own width if
  thinner. So at a low scale thin outlines and small points look heavier than at full size.
- The 2D pass is laid out in the shown size (shapes and text keep their size and place) and rasterized at the rendered
  one, so it softens with the scene.
- Level of detail selection, texture residency demand and the light tiles use the rendered size: an error that is not
  rendered is not worth its triangles or texels.
- Mouse picking reads the rendered pixel under the cursor ([mouse-picking.md](mouse-picking.md)).

## One frame, several views

Before recording, when any view is rendered, `LightingManager::update` writes the frame's lights and chooses their
shadow maps for the rendered views' cameras
([lighting-and-shadows.md](lighting-and-shadows.md#which-lights-get-a-shadow-map)).
`recordOffscreenCommandBuffer` then records, in order:

1. Uploads, even with no view.
2. `Renderer3D::updateSceneData` once for all rendered views: the object table, the point and spot light shadow lists,
   and each view's own culled lists, with the directional light cascades fitted to that view and their lists (raster
   only), all in the one draw-slot buffer.
   The picking lists are built once against the picking view (`choosePickingView`: the first hovered rendered view,
   else the first rendered one) and hold only the submissions whose view mask includes it.
   `recordSkinning` follows, and poses the frame's [skinned rigs](#skinned-rigs) for every pass after it.
   `getVolumeChunkCounts()` reports the first rendered view's counts.
3. The point and spot light shadow maps once (raster), or under ray tracing, which draws no shadow map, its preparation
   once (foliage triangles, static shadow BLAS, TLAS, cloud uniform).
4. For each view, in a "View" GPU span: its camera uniforms, then (when it has cascades) its directional light shadow
   maps, its
   viewport, picking (the picking view only), its outline mask, then the scene into its target in this order: what is
   opaque, traced or raster; what blends (smoke, particles, tested and x-ray lines, the grid); the overlays (outlines,
   on-top lines and, if the view draws 2D, `Renderer2D`). A view with [fog](#volumetric-fog) applies it between the
   first two. Then the post chain into its display image.

The camera-dependent uniforms (the scene camera, the lighting camera position, the directional lights' shadow array
with the view's cascades, the foliage view projection, the smoke transforms, the ray tracing camera) are shared by the
views of a frame, so each view records them with `vkCmdUpdateBuffer` (`UniformBuffer::recordUpdate`) outside a render
pass, between a barrier that waits for the earlier views' reads and one that makes the writes visible
(`Renderer3D::recordViewUniforms`). Anything else a frame writes from the host into a per-frame buffer while recording
is written once per frame, before the first view. The traced color and depth images are set 2 of the ray tracing
pipeline, allocated per frame by each view's target. A descriptor set that has been bound in the command buffer being
recorded is never rewritten.

### Recording views on several threads

Step 4 is split by view when the frame has at least two and their lists together hold `s_parallelViewDraws` draws
(`recordsViewsApart` in `ViewRecording.h`, counted by `Renderer3D::countViewDraws`). Each view then records into a
`SecondaryCommandBuffer` of its own, on the `JobPool`'s free workers and the frame thread, and the offscreen buffer
executes them in the views' order. The commands and their order are the serial path's, so the barriers between views
hold as they are. One view, or few draws, is recorded straight into the offscreen buffer, since waking workers costs as
much as about 200 draws. A view is not split further: a frame with one view records on the frame thread.

- A command pool belongs to one thread at a time, so each secondary buffer has a pool per frame in flight. A view's
  passes begin and end inside its buffer, which therefore inherits nothing, and nothing bound before it carries over.
- `recordView` may change only what is its view's: its `RenderTarget`, its `RenderInfo`, its command buffer, the scratch
  of its view slot (`ParticlePipeline`), and in the picking view the mouse picker. What the views share is made first, in
  `RenderingManager::prepareViewRecording`: the ray query pipelines and traced fog pass that are created on first use,
  and the foliage texture's descriptor. `Renderer3D`'s recording functions are `const` for the same reason.
- GPU spans and command counts gather in the secondary buffer and join the frame's when it is executed
  ([profiling.md](profiling.md#gpu-spans)).
- The first view to sort a particle system claims its sort readback (`ParticleSystem::requestSortReadback`), so a frame
  that wants one records its views in turn (`Renderer3D::wantsViewsInOrder`).

The headless test `viewRecording` checks the split itself with stand-in recordings: the serial path's order of draws and
spans, the choice of path and what a failure does. It cannot see state that `recordView` shares by mistake; compare
captures and run the validation layers for that.

## 2D shapes

`Renderer2D` turns every call into one `Instance2D` (the 2D affine transform, two vectors of shape data and the fill)
in a single list in call order, and `appendShape2D` (`Draw2DRuns.h`, headless test `draw2DRuns`) counts neighbors of
one kind, and for glyphs one font, into a run. `upload` copies the list once per frame, before any view records, into a
host-visible vertex buffer per frame in flight (grow-only, the replaced one retired, none until something 2D is drawn).
Each view that draws 2D pushes its 2D screen size (from the [shown size](#render-resolution)) once and draws each run with one instanced call, so the shapes are
painted in call order. The 2D pipelines neither test nor write depth and use no alpha to coverage: blending alone
applies an alpha. `shaders/2D/Ellipse.frag` computes its edge coverage from the position inside the ellipse, before
the transform.

## Multisampling

`RenderingManager::setMultisampling` (`EngineConfig::Rendering::multisampling`, `Multisampling.h`, headless test
`multisampling`) chooses the samples of the views' scene passes. `automatic`, the default, is 1 while every live view
shades deferred and 4 once one shades forward. It goes by the view's `getShading`, so ray tracing does not change it.
A count the device lacks falls to the next lower one (`chooseSampleCount`); `GpuCapabilities::msaaSamples` is the
highest it has. `getSampleCount` is the count in effect, kept on the `LogicalDevice`.

`doRendering` applies a change before it lays out the views, whether a setter, a new view or a view's shading made it:

- Pipelines drawn in the scene pass are made again (`PipelineManager::recreateScenePipelines`): the 2D, render object,
  sky, deferred lighting, trace composite, outline, grid, fog apply, foliage, line, dots, smoke and particle draws.
  The swapchain pass's, and the G-buffer, velocity, shadow, picking, outline mask, post, compute and ray tracing ones,
  are always one sample and stay. The engine has no pipeline cache, so this compiles them again and the frame stalls
  for as long as the driver takes (16 ms for the longest frame of a `manyLights` run toggling the count, on an RTX 3070 Ti, whose driver caches).
- Each view's scene color and depth images are made again (`RenderTarget::recreateSceneAttachments`). The scene image
  stays, so its sets, the histories and the exposure carry over. Without the memory the view gets a new target, as
  after a resize.

With `automatic`, an application whose views shade forward has the scene pipelines made a second time on its first
frame, unless `EngineConfig` sets the count. If a change throws, `render()` ends its frame without drawing, and the next
frame does the whole change again: new pipelines and images replace old ones only once they exist.

The old pipelines and images are retired through the deferred destruction queue. With one sample there is no
multisampled color image and no resolve: the pass draws into the scene image. Foliage then has no alpha to coverage,
which with one sample would dither it; its discard and blending remain.

The swapchain pass, which draws the main window view's image and ImGui, is always one sample, straight into the
swapchain image, with no depth.

At 1580 x 858 on an RTX 3070 Ti, `manyLights --raster` (100 point lights) holds 1004 MiB of device local memory with 8
samples, 874 with 4 and 745 with 1, and its "Scene" span takes 0.50, 0.36 and 0.29 ms; at 2560 x 1440, 1.21, 0.89 and
0.70 ms.

## Scene color and the post chain

- The scene pass color, its resolve image and the traced color are `sceneColorFormat` (RGBA16F, `RenderTargetFormats.h`)
  and hold unclamped values. Every pipeline drawn in the scene pass renders into that format, which is the
  `GraphicsPipelineOptions` default.
- After the scene pass, outside its render pass, each view runs a post chain built every frame from its settings
  (`buildPostChain` in `PostChain.h`, headless test `postChain`) over its own images, in a "Post" GPU span with one
  nested span per pass. A pass is a transform (reads a source image, writes the next one), a temporal pass (reads the
  chain's image and writes the view's history image, which then is the chain's image), a side pass (writes images of
  its own and leaves the chain's image alone, like `bloom`) or the final pass. Transforms ping-pong between the scene
  resolve image and a ping-pong image of the target, which exists only if some pass can be a transform (none can
  today), and the last pass, `tonemap`, writes the view's 8-bit display image (`displayColorFormat`). The display
  image is what ImGui and the swapchain blit sample; nothing else samples the scene resolve image.
- Each pass is a fullscreen triangle in a single-sample pass without depth that reads its source through the target's
  sampled-image set (`RenderTarget::getPostSourceDescriptorSet`) and discards its destination's old contents
  (`beginPostRendering`, `endPostRendering`).
- `tonemap` scales the scene color by the view's exposure, stores NaN as 0 and maps the rest to [0,1] with the view's
  operator. It writes alpha 1: `ImGui::Image` draws the display image alpha blended, so every final pass writes it
  opaque. Blending in the scene pass keeps an opaque pixel opaque too
  ([pipeline rules](../../source/components/pipelines/AGENTS.md)); nothing reads the scene's alpha.
  A view's `PostProcessSettings` (`PostProcess.h`; `ViewConfig::postProcess`, `View::setPostProcessSettings`,
  validated by `isValidPostProcessSettings`) choose the `TonemapOperator`: `clamp`, `reinhard`, `acesFitted` (the
  Narkowicz fit) or `khronosPbrNeutral`. The defaults, `clamp` and a manual exposure of 0 EV (a scale of exactly 1),
  change no color before the 8-bit write. The curves are in `post/Tonemap.glsl`, mirrored by
  `Exposure.h` (headless test `exposure`, which also reads the shader's constants). The operator and the manual scale
  are push constants (`TonemapPush`), so a change costs nothing and the shader's branch on the operator is uniform
  across the draw.
- `tonemap` and `tonemapBloom` then dither (`PostProcessSettings::dither`, on by default): `ditherToDisplay`
  (`post/Dither.glsl`, headless test `blueNoise`) adds triangular noise of one 8-bit step, less within a step of 0 or
  1 so both stay exact, which turns the bands of a smooth gradient into fine grain. The noise is one texel per
  rendered pixel of a 64 x 64 blue noise texture (`assets/noise/blueNoise.064.tex`, written by
  `blueNoise --generate PATH`), fixed on the image, so a still scene gives the same image every frame and a view rendered
  below its shown size has coarser grain. `RenderingManager` owns the texture and its set; its four channels are
  independent, for later fragment passes to share. It costs one texel fetch a pixel; off (a push constant, or
  `--no-dither` in the test apps) the written colors are the tonemap's own. Debug views are not dithered.
- A manual exposure scales by 2^`exposureEv` and records no pass, barrier or buffer write. It is not free of state:
  each view's `RenderTarget` still holds the two small exposure buffers (the 1 KiB histogram and the 16 B state) and
  one exposure descriptor set per frame in flight, and the tonemap pass binds that set 1 every frame, since its shader
  declares the buffer. An automatic exposure measures the view's scene image each frame in an "Exposure" GPU span
  before the tonemap pass: `post/ExposureHistogram.comp` counts luminance into a 256 bin histogram over log2
  luminance in [-12, 12] (bin 0 holds black and out of range pixels). It samples every second texel in x and y: a
  workgroup of 16 x 16 threads, each over 4 x 4 samples, covers a 128 x 128 tile and reads a quarter of its texels,
  counting them in shared memory and adding its used bins to the global histogram. Then `post/ExposureAverage.comp`
  averages the other bins over the sampled texels (`histogramSampleCount`, ceil(width / 2) * ceil(height / 2)), adapts
  the stored log luminance toward that mean at `brightenSpeed` or `darkenSpeed` per second (the frame time, at most
  0.25 s) and writes the scale that brings it to middle grey, plus `exposureEv` as compensation, within `minEv` and
  `maxEv`; it clears the histogram. A frame with no lit sampled texel targets the bottom of the range, so the
  exposure rises toward `maxEv`. The tonemap pass reads the scale. `ExposurePipeline` records the passes and their
  barriers; the histogram and the exposure are buffers of the view's `RenderTarget` (one of each, not per frame: the
  GPU uses them in submission order), zeroed by `updateBuffer` in the first frame that measures, behind a barrier
  after the earlier frames' reads of them, which `ExposurePipeline` then waits for in that frame only. A change of
  the view's extent builds a new target (`View`), with fresh buffers, so the exposure snaps to the new measurement; a
  swapchain rebuild that leaves the view's extent as it was keeps the adaptation. Switching back to automatic
  adapts from the last measurement.
- Bloom (`BloomSettings`, off by default) is a side pass in a "Bloom" span after "Exposure", before the tonemap: a
  chain of up to six mip levels of one image, level 0 half the view's extent (`bloomLevelExtent`, `bloomMipCount` in
  `Bloom.h`, headless test `bloom`, which also reads `post/Bloom.glsl`). `bloomPrefilter` reads the scene image with a
  13 tap, Karis weighted filter, scales by the exposure, keeps the part above `threshold` with a soft knee
  (`bloomThresholdWeight`) and writes level 0; `bloomDownsample` filters each level into the next; `bloomUpsample` adds
  a tent filter of `radius` texels of each level into the one above it (additive blend, so the result ends in level 0).
  The `tonemapBloom` pipeline (`TonemapBloom.frag`, the same tail as `tonemap`) then adds level 0 times `intensity` to
  the scaled scene color before the operator. Level barriers are in `BloomPass.cpp`.
- Bloom is on while `bloomActive` holds: it is enabled and its intensity is above 0, so an intensity of 0 records and
  holds nothing. The bloom values are clamped to `s_bloomMaxValue` (8192), and each scene tap is sanitized (NaN as 0,
  clamped to that cap) before the filter, so a hot pixel cannot spread or overflow the 6 levels that add up in a
  B10G11R11 or half float texel.
- The bloom images (`BloomTarget`, in the view's `RenderTarget`) exist only while the view's bloom is on: they
  are made before the frame that first records bloom (`RenderingManager::collectRenderedViews`) and retired through
  the deferred queue when bloom turns off or the view stops rendering. A view-extent resize takes them with the old
  target. The post chain is built
  from whether the target holds them, as collection left it, so a settings change in between cannot reach a bloom pass
  without images. A view without bloom records no bloom pass, barrier or draw, binds no bloom set and holds no bloom
  image. There is one chain per view, not one per frame in flight: its barriers order a frame's passes after the
  previous frame's reads. The format is `PhysicalDevice::getBloomFormat()`: `B10G11R11UfloatPack32` where it can be
  blended and linearly filtered as a color attachment, else RGBA16F (the spec requires the B10G11R11 features, so the
  fallback is defensive).
- The scene holds linear light or display values, by the [lighting space](#lighting-space). In the `display` space the
  operators and the 0.18 middle grey reshape the range rather than manage color: a scene lit for that look comes out
  darker under automatic exposure than in the `linear` space, and `exposureEv` compensates.
- Outlines, on-top lines and 2D are drawn in the scene pass, so they pass through the chain.
- [Volumetric fog](#volumetric-fog), off by default, is applied in the scene pass, so the whole chain reads the fogged
  image.
- A debug view (`PostProcessSettings::debugView`, `PostDebugView`) replaces the tonemap as the chain's only pass with a
  fullscreen pass that shows an internal image. While one is shown the chain has no bloom and the automatic exposure
  is not measured, since nothing reads them.
  - `PostPass::velocityDebug` shows the velocity buffer ([Velocity buffer](#velocity-buffer)).
  - `PostPass::gbufferDebug` shows one channel of the [G-buffer](#g-buffer).
  - `PostPass::lightTileDebug` (`post/LightTileDebug.frag`) lays a heat map of the
    [light tiles](lighting-and-shadows.md#light-tiles) over the scene, red at 32 lights and white above.
    `PostDebugView::lightTiles` counts the lights of each tile's mask and those without a range;
    `lightTilesWalked` counts what a fragment at the pixel's depth would walk, leaving the background as it is. The
    depth is the velocity prepass's, so a traced view counts for the surfaces the camera sees, not for what mirrors
    show, and geometry the prepass skips counts as background.
- Temporal anti-aliasing (`TaaSettings`, off by default) is a pass of its own kind, `PostPassKind::temporal`, not a
  transform: a "Temporal" span between "Exposure" and "Bloom" that writes the view's history image, so the bloom and the
  tonemap read its output; [Temporal anti-aliasing](#temporal-anti-aliasing) has it.
- A new pass is an enumerator of `PostPass`, its span name and pipeline in `postPassName` and `postPassPipeline`, a
  `PipelineType` with its pipeline (`PipelineManager::createMiscPipelines`; an HDR pass renders into
  `sceneColorFormat`), and a place in `buildPostChain` before `tonemap`. The scene resolve image is also readable by
  compute (`endOffscreenRendering`), for measurements like the exposure's.

## Lighting space

`EngineConfig::Rendering::lightingSpace` (`utilities/LightingSpace.h`), chosen at startup, says what the scene's values
are. `linear`, the default, decodes sRGB inputs on the way in, lights and blends in linear light, and encodes once, at
the end of the final pass (`tonemapToDisplay`, `post/Tonemap.glsl`). `display` converts nothing: lights add up in the
values the display takes. It is the older look, kept for one release.

A scene tuned for `display` looks washed out in `linear`, since its light intensities are linear factors there. An
ambient intensity `a` and a full light `a + d` that showed those values on white show them again as
`linearFromSrgb(a)` and `linearFromSrgb(a + d)`: 0.1 becomes 0.01, 0.2 becomes 0.033 and 0.5 becomes 0.21. That holds
only where the light shines head on. A slanted surface dims with the cosine in linear light, which shows brighter than the
same cosine did in `display`, so a scene of slanted or distant surfaces wants less diffuse: matched to how one surface
looked, at cosine times attenuation `c`, it is `(linearFromSrgb(a + d * c) - linearFromSrgb(a)) / c`.

| Input | In the `linear` space |
|-------|-----------------------|
| `TextureContent::color` textures (the default of `loadTexture`, specular maps too), foliage leaves, cube maps | sRGB: decoded by their image format |
| `TextureContent::data` textures, noise, glyph coverage | linear: used as given |
| volume material colors and textures | sRGB: converted (a palette takes no data textures) |
| light colors | sRGB: converted |
| the sky: its colors, and its glow and stars, which add to them | sRGB: the finished sky is converted, so it looks the same in both spaces |
| particle color keys (the color between two of them), the gray of smoke, the cloud's brightness | sRGB: converted |
| 2D, text, line and outline colors | sRGB: converted |
| the surface colors built into the curtain, crosses, dots and snake shaders | sRGB: converted |
| light ambient, diffuse and specular intensities | linear: used as given |
| fog albedo and ambient intensity | linear: used as given |
| exposure, the bloom's threshold, knee and intensity | linear: used as given |
| every alpha, of textures and colors | linear: used as given |

- A mix between two authored colors (the sky's gradient, a particle's color keys, a cloud over the sky) is made in
  display values and converted once (`mixAsDisplayed`, `sceneColorPastWhite`): mixed after the conversion, the colors
  between the two come out paler than authored. Only light is summed and blended in linear light.
- A color above 1 is a display color times a brightness, its largest component: it keeps its hue and grows linearly.
  The sky's finished color keeps each channel's excess above 1 instead, so its glow clips as it does in `display`.
- Blending is linear too, so translucent 2D shapes, text edges, lines and particles look different than in `display`.
- C++ converts what it packs (`sceneColor`); shaders use `common/SceneColor.glsl`, whose constant every pipeline sets
  (`pipelines/LightingSpecialization.h`). Each is the identity in `display`.
- Color textures and palettes have sRGB formats, and the [G-buffer](#g-buffer) stores its colors sRGB encoded. ImGui
  draws in display values, so `Texture::getImGuiTexture` shows an sRGB image through a UNORM view of it.
- Mip levels of sRGB textures are averaged in linear light, which takes longer
  ([making the levels](resources.md#making-the-levels)).

## Velocity buffer

- A view that wants velocity (`velocityWanted(settings, shading)` in `PostProcess.h`: a debug view, temporal
  anti-aliasing, fog, which reads only its depth, and the [G-buffer](#g-buffer)) records a velocity prepass, a
  "Velocity" GPU span before its "Scene" span (after it, and before any fog, in a view with a G-buffer), into a
  `VelocityTarget`: a single-sample `velocityFormat` image (RG16F) and a single-sample depth image
  (`PhysicalDevice::findDepthFormat`), at the view's extent, both sampled by later passes through one set
  (`RenderTargetLayouts::getVelocityImagesDescriptorSetLayout`: velocity at binding 0, depth at 1, readable by the
  fragment and compute stages; the temporal resolve reads it in the fragment stage). A view that does not want it
  records no pass or barrier, writes no buffer, and holds no image, set or previous-model data.
- Convention (`shaders/common/Velocity.glsl`, mirrored by `Velocity.h`; headless test `velocity` reads both): a
  pixel's velocity is its UV now minus its UV in the previous frame, both from the unjittered view-projections (UV is
  clip xy / w * 0.5 + 0.5, origin top left), so it points from where the surface was to where it is, and one pixel is
  1 / extent. Pixels no drawn geometry covers keep the cleared velocity (0, 0) and depth 1; a consumer gets their
  camera-only motion with `cameraVelocity`, from the depth and the two view-projections. A current or previous position
  at or behind the camera plane gives no motion, and each component is clamped to +-2 UV (`s_velocityMaxUv`), so a
  previous position just in front of the plane never overflows the half float image or gives infinity or NaN. Jitter
  belongs only in the matrices that place `gl_Position`; the velocity matrices live apart in `VelocityCamera`
  (`shaders/common/VelocityData.glsl`), so the jitter of temporal anti-aliasing never reaches them; the prepass's
  `gl_Position` takes the jittered scene camera, so its depth lines up with the scene's pixels.
- The prepass is its own dynamic rendering pass (clear velocity to 0, depth to 1). In a view with a
  [G-buffer](#g-buffer) the G-buffer pass clears and draws its share first, and the velocity pass follows the scene
  pass, adding the rest. It reuses the view's culled, sorted
  draw lists (`Renderer3D::renderVelocity`; nothing is culled or sorted again) and draws the opaque geometry through
  the velocity variants (`velocityPipelineFor` in `PipelineTypes.h`, which also says whether the variant declares the
  main pipeline's push constants): object, ellipticalDots, noisyEllipticalDots and cubeMap share
  `velocityObjectCullBack`; magnifyWhirlMosaic has `velocityObject`; texturedPlane has `velocityTexturedPlane`, which,
  as the [cut-out](#alpha-cutout) variant of `velocityObjectCullBack`, reads the material at set 1 and discards; curtain
  and bumpyCurtain have `velocityCurtain`, which
  displaces with the same `curtainPosition` and is the only variant that pushes the main pipeline's constants (the
  others' are fragment-only); volume surfaces have `velocityVolumeSurface`; swordferns draw through the foliage
  pipeline's own velocity pipeline (`FoliagePipeline::beginVelocityRendering`), cut out at `FOLIAGE_DISCARD_ALPHA` and
  posed at the current and the previous foliage time, so sway shows as motion; the application changing a fern's params
  between frames is not tracked ([foliage.md](foliage.md)). Particles, smoke, lines, the grid, 2D, outlines and the sky
  are not drawn, and neither are the crosses and snake pipelines (their geometry shaders emit the surface), so those
  pixels hold the background value. Each variant culls as the main pipelines it stands for do (back faces for
  `velocityObjectCullBack`, none for the rest), with the same counter clockwise front face, so the prepass covers the
  surfaces the scene pass draws.
- Previous transforms: a view's previous unjittered view-projection is kept in the `MotionHistory` of its
  `VelocityTarget`, so it starts over (previous = current) when the target is made (velocity first wanted, or the view
  resized) and after `View::resetMotionHistory()`. It reaches the shaders in `RenderInfo::previousViewProjection`,
  uploaded per view with the scene camera. An object's previous model matrix is kept on the `RenderObject` and the
  `VolumeSurface` (`TransformHistory`, written by the renderer), not in `ObjectData`: `Renderer3D::updateSceneData`
  counts frames, and at an object's first submission in a frame its history gives the matrix it was submitted with the
  frame before, or its current one when it is new or was not submitted the frame before (a gap resets it, so an object
  that was off screen does not streak). The first submission's matrix is what the next frame's previous comes from: a
  later submission of the same object in a frame with the same matrix gets the same previous, and one with a different
  matrix has no history (its previous is its own matrix). The previous models are a second storage buffer per frame in
  flight, by the same table slot, written only in a frame some rendered view records velocity
  (`ObjectTable::reservePrevious`) and retired when a frame has no such view (`ObjectTable::releasePrevious`), so a
  scene that wants no velocity holds none; they are made again at the next want and kept while it lasts. A slot the
  write does not visit ([below](#submitting-objects)) was at rest in every frame it was passed over, which its history
  is told before it is next used (`SlotVisits::keepHistory`, `TransformHistory::restUntil`). An unchanged
  slot whose history is at rest (`TransformHistory::rest`: submitted the frame before too, with no motion) is only
  counted, and its previous model is written only into a copy that is behind its last motion
  (`SlotChanges::writePreviousModel`). The velocity set (set 2 of the velocity pipelines) binds them with the
  `VelocityCamera` uniform. A view that needs no velocity leaves both alone.
- The velocity image is not one per frame in flight: like the bloom's it is written and read inside one command buffer,
  its barriers order a frame's passes after the previous frame's reads, and it is retired through the deferred queue
  when the view stops wanting it (`RenderTarget::setVelocityWanted`, from `collectRenderedViews`, as bloom is). The
  recording follows that collected decision (`RenderInfo::velocity`), never the live settings.
- Ray tracing needs no change: a traced view still has the raster draw lists, so the same prepass serves it (the traced
  image keeps its own hit shading; only the velocity is rasterized). Geometry the prepass skips has the background
  value there too.
- The debug view (`post/VelocityDebug.frag`, `PostPass::velocityDebug`, `--debug-view velocity` in the shadows test
  app) shows motion as color: the hue is the direction in the image (red toward +x, the right, a quarter turn on
  toward +y, down), the brightness the length in pixels as sqrt(pixels / 4) up to 1. Geometry with no motion is dark
  grey and background is black.

## G-buffer

- What a view's surfaces hold for a full-screen pass to light them from. A view has one while
  `gbufferWanted(settings, shading)` (`PostProcess.h`) holds, for [deferred shading](#deferred-shading) and for its
  G-buffer debug views, and for [ray query shading](#ray-query-shading); `collectRenderedViews` decides it once per
  frame
  (`RenderInfo::gbuffer`). A view without one records no pass or barrier for it and holds no image or set. It is
  rasterized, for a ray traced view too, single sample, at the view's extent.
- It implies velocity: the velocity and depth images are those of the view's `VelocityTarget`, so there are no variants
  without them. `GBufferTarget` adds three images (`RenderTargetFormats.h`), for 20 bytes a pixel in all:

  | Image | Format | Holds |
  |-------|--------|-------|
  | color | RGBA8 | the albedo; alpha above 0.5 marks a pixel whose lighting is deferred (a volume surface writes 0.75, an object above 0.9: the error of its [level of detail](#levels-of-detail) in a ray query shaded view, else 1), 0 the others |
  | specular | RGBA8 | the specular color; alpha is the reflectivity in a ray query shaded view, else unused |
  | normal | RG16F | the unit world normal, octahedral (`shaders/common/GBufferNormal.glsl`) |
  | velocity | RG16F | as in the [velocity buffer](#velocity-buffer) |
  | depth | `findDepthFormat` | as in the velocity buffer |

  The colors are those the forward shaders light with, in the [lighting space](#lighting-space). Color and specular are
  UNORM in `display` and sRGB formats in `linear`, where 8 bits of linear values would band in the dark; alpha is linear
  in both. The debug view shows them as the display takes them. RG16F is used because the spec requires it as a
  color attachment, which it does not for the 16 bit normalized formats. A stored normal is within about 0.001 radians
  of the one encoded. A zero normal encodes as +Z.
- The order of a view with a G-buffer, around its scene pass, from the view's culled, sorted draw lists:
  1. the G-buffer pass ("G-buffer" span) clears all five images and draws what `gbufferPipelineFor`
     (`PipelineTypes.h`) takes: the `object` pipeline and the volume surfaces. So a pixel is marked wherever such a
     surface is, also where something drawn later lies in front of it, with that surface's own depth;
  2. the scene pass, whose [lighting pass](#deferred-shading) of a deferred view reads that depth. Nothing else
     recorded before the velocity pass may read the velocity or depth images, which are not complete yet. A view with
     [fog](#volumetric-fog) draws only what is opaque here, and the rest, which reads the depth, after that pass;
  3. the velocity pass ("Velocity" span, after "Scene") loads velocity and depth and draws only what the G-buffer does
     not hold (`velocityPassPipelineFor`), so the post chain reads the velocity and depth of what is nearest, the same
     as after the one velocity prepass of a view without a G-buffer. Where two surfaces tie in depth, the G-buffer's
     keeps the pixel.

  The barriers, the passes running even with nothing to draw:

  | When | Images | Source stages and access | Destination stages and access | Layout |
  |------|--------|--------------------------|-------------------------------|--------|
  | before the G-buffer pass | all five | fragment, compute shader; none | color output, color write (depth: fragment tests, depth read, write) | undefined to attachment |
  | after it | color, specular, normal | color output, color write | fragment, compute shader; sampled read | to shader read only |
  | after it (`readDepth`) | depth | fragment tests, depth write | fragment, compute shader; sampled read | to depth read only |
  | before the velocity pass (`resumeRendering`) | velocity | color output, color write | color output, color read, write | stays attachment |
  | | depth | fragment, compute shader; none | fragment tests, depth read, write | to depth attachment |
  | after it (`endRendering`) | velocity, depth | color output, color write (depth: fragment tests, depth write) | fragment, compute shader; sampled read | to read only |

  "Fragment tests" is both the early and the late stage.
- The G-buffer's vertex shaders place `gl_Position` as the forward ones do, and its fragment shaders take albedo,
  specular color and normal through the includes the forward shaders use (`ObjectMaterial.glsl`,
  `VolumeSurfaceMaterial.glsl`). The velocity and depth are single sample, so at a silhouette they need not match a
  multisampled scene pass sample for sample.
- The debug views (`post/GBufferDebug.frag`, `PostPass::gbufferDebug`, `--debug-view gbufferColor`,
  `gbufferSpecular`, `gbufferNormal` or `gbufferDepth`) show the color, the specular color, the normal as
  0.5 + 0.5 n, and the distance in front of the camera on a log scale up to the far plane. Color, specular and normal
  show the G-buffer's surfaces also behind what is drawn forward, a curtain for one. The depth is read after the
  velocity pass, so the depth view shows what is nearest. Unmarked pixels are magenta: bright over geometry, dark over
  the background, and in the depth view a tint over their shade.

## Deferred shading

- `View::setShading` (`ViewConfig::shading`) picks `ViewShading::deferred`, the default, or `forward`, from the next
  frame on. `collectRenderedViews` decides it once per frame (`effectiveShading` in `ViewRules.h`,
  `RenderInfo::deferred`); recording never reads the view's setting. A ray traced view is not deferred, though it may
  take its first surfaces from the G-buffer ([ray query shading](#ray-query-shading)).
- A deferred view draws what `gbufferPipelineFor` takes (the `object` pipeline and the volume surfaces) into its
  [G-buffer](#g-buffer) only. In the scene pass a fullscreen triangle (`lighting/DeferredLighting.frag`,
  `PipelineType::deferredLighting`, the "Deferred lighting" span inside "Scene") lights each marked pixel once and
  writes its depth to every sample, before everything else, which is drawn forward over it as in a forward view. A
  frame with nothing for the G-buffer draws no lighting pass.
- The lights are summed by `common/SurfaceLighting.glsl`, which `objects.frag` and `VolumeSurface.frag` use too, from
  the same shadow maps and the same [light tiles](lighting-and-shadows.md#light-tiles).
- The position is rebuilt from the depth (`common/DeferredPosition.glsl`, `Deferred.h`, headless test `deferred`): the
  view depth from the projection's terms, then the ray through the pixel's center, rotated into the world by a matrix
  composed in double precision from the jittered projection that rasterized it. What limits it is the depth image: a
  32 bit float depth moves a point along its ray by about d² / near / 2^25 at view depth d, so with near 0.1 and far
  1000 about 0.00004 world units at 10, 0.004 at 100 and 0.7 at the far plane. A 24 bit depth, where the device has no
  float one, costs about half as much again at the far plane and nothing near the camera. Raising the near plane
  shrinks both.
- What differs from forward shading, away from silhouettes, is rounding: that of the position, and of the 8 bit
  colors and the octahedral normal. It shows where a light is decided by a hard step (the edge of a spot light's cone,
  a shadow map comparison), which can fall to the other side in single pixels.
- **Silhouettes have no multisampling.** The G-buffer is single sample, so the edges of deferred surfaces alias; use
  temporal anti-aliasing with a deferred view.
- When the scene pass is multisampled, what is drawn forward in front of a deferred surface keeps its multisampling:
  the surface is in the G-buffer behind it too, so the samples a leaf or a curtain's edge leaves uncovered show that
  surface, lit.
- Other effects of the one depth per pixel, when multisampled: a deferred surface's edge can reach into the uncovered
  samples of a forward edge beside it, and lines lying on a deferred surface test against the depth at the pixel's
  center for every sample. The grid does too, so `Grid.frag` pulls its depth forward by half a pixel of the plane's slope and a little more, and
  it draws over a surface lying on its plane in forward and deferred views alike, and over a depth tested line lying
  there. The little more is a fixed depth step, which covers more world distance the farther the camera is.
- **When to choose forward.** Deferred shading lights each pixel once, whatever the overdraw. It is the default because
  it keeps complex scenes fast: where many lights reach the same pixels, where surfaces are drawn over one another, or
  where objects are small on screen. It costs a fixed time per pixel, the G-buffer's memory and the multisampling of the
  silhouettes, so forward shading suits a simple view that must keep those edges without temporal anti-aliasing, or
  that is short of memory. A forward view also turns multisampling on for every view ([above](#multisampling)).

  GPU ms a frame, forward / deferred, at 8 samples, with `manyLights --raster --no-shadows` (and `--forward`) in Release on an
  RTX 3070 Ti (half point, half spot lights, no temporal anti-aliasing). `--overdraw` N hides N layers under the ground
  and draws them first, the worst order for forward shading:

  | Size, overdraw | 16 lights, range 12 | 256, range 12 | 1000, range 12 | 1000, range 4 | 4000, range 4 |
  |----------------|------|------|------|------|------|
  | 1920x1080, 0 | 0.48 / 0.64 | 1.02 / 1.03 | 3.12 / 2.63 | 0.56 / 0.70 | 0.97 / 1.06 |
  | 1920x1080, 4 | 0.74 / 0.78 | 2.72 / 1.17 | 8.93 / 2.93 | 0.80 / 0.84 | 1.72 / 1.19 |
  | 1920x1080, 16 | 2.19 / 1.19 | 7.74 / 1.58 | 26.3 / 3.24 | 2.21 / 1.24 | 2.75 / 1.61 |
  | 2560x1440, 0 | 0.77 / 1.06 | 1.77 / 1.80 | 5.24 / 4.33 | 0.89 / 1.13 | 1.55 / 1.64 |
  | 2560x1440, 4 | 1.22 / 1.31 | 4.47 / 2.16 | 14.9 / 4.58 | 1.27 / 1.39 | 2.58 / 1.97 |
  | 2560x1440, 16 | 3.85 / 2.06 | 12.5 / 3.03 | 44.2 / 5.39 | 3.85 / 2.36 | 4.43 / 2.93 |
  | 3840x2160, 0 | 1.66 / 2.53 | 3.89 / 3.96 | 10.6 / 9.14 | 1.87 / 2.53 | 3.18 / 3.61 |
  | 3840x2160, 4 | 2.70 / 3.21 | 9.63 / 4.66 | 31.7 / 9.71 | 2.85 / 3.33 | 5.04 / 4.17 |
  | 3840x2160, 16 | 8.11 / 4.92 | 26.7 / 6.18 | 94.1 / 11.6 | 8.13 / 5.02 | 8.86 / 5.90 |

  A deferred view takes 42, 78 and 162 MiB more at the three sizes, or 25, 45 and 96 when temporal anti-aliasing or fog
  has it record velocity anyway.

## Temporal anti-aliasing

- A view with `TaaSettings::enabled` (`taaActive`) jitters its projection, resolves each frame against its history and
  so averages the sub-pixel samples of several frames. It also wants velocity ([Velocity buffer](#velocity-buffer)), so
  it records the prepass and holds the velocity images. `RenderingManager::prepareViewTarget` decides it per view, like
  bloom and velocity (`RenderTarget::setTemporalWanted`, not with the velocity debug view), and the recording follows
  that collected decision (the target holds a `TemporalTarget`, `RenderInfo::jitter`), never the live settings. A view
  without it records no pass or barrier, holds no image and has a zero jitter, so its matrices are what they were.
- Jitter (`Temporal.h`, headless test `temporal`): an 8 phase Halton(2, 3) sequence, minus its mean so a cycle averages
  to no offset, in pixels within [-0.5, 0.5]. The phase advances once per rendered frame of the view
  (`TemporalHistory::advance`, in `collectRenderedViews`) and starts over with the history. `jitterProjection` moves the
  image by the jitter, right and down for positive values: clip x and y gain `ndc * w`, which takes `proj[2][0]` and
  `proj[2][1]` minus `2 * jitter / extent` (a positive term would move it the other way; the Y flip is already in the
  projection, so both axes have the same form). Depth and w do not change.
- Who is jittered: `RenderInfo::getJitteredProjectionMatrix()` is for everything that rasterizes or traces into the
  view's scene color: the scene camera uniform (so the scene pass, the outline mask and the velocity prepass's
  `gl_Position`), the grid, the sky pass's `projInverse`, lines, the foliage view projection, particles, smoke and the
  ray tracing camera (primary rays go through the jittered `projInverse`). `getProjectionMatrix()` stays unjittered,
  and is what culling (scene, picking and outline lists, particle systems), mouse picking, the directional cascades'
  fit to the camera frustum and the velocity camera's view-projections use, so the velocity carries no jitter. The
  picking pass reads the scene camera unjittered: a view that picks writes the camera unjittered first and the
  jittered one after the picking pass (`Renderer3D::recordJitteredSceneCamera`, behind a barrier that also waits for
  the first write), and a view that does not pick writes it once. A change that adds a user of the projection chooses
  one of the two on purpose.
- The resolve (`post/TemporalResolve.frag`, `post/Temporal.glsl`, mirrored by `Temporal.h`) reads the chain's image (the
  scene resolve), the history and the view's velocity and depth. It takes the velocity of the closest depth in the 3 x 3
  neighborhood, so an edge keeps the motion of what is in front. Where nothing opaque is around (depth 1) the pixel is
  sky, a direction at infinity, so only the camera's rotation moves it (`skyVelocity`): its world position minus the
  eye is a point at w = 0 that a translation of the camera does not move, reprojected with the previous
  view-projection through the push constants `clipToPreviousDirection` and `worldWRow` (built in double precision by
  `makeTemporalResolvePush`; `cameraVelocity` and the velocity buffer keep their own convention, which places that
  background at a finite distance). It samples the history at `uv - velocity` with an optimized Catmull-Rom filter
  (five bilinear taps, not below 0) and clips it, in YCoCg, along the line to the mean into the box of the 3 x 3 mean
  plus and minus one deviation of the current frame. The result blends the current color in by `currentWeight`, scaled
  by 1 / (1 + luma) of each side so a bright flicker does not win, where luma is the exposed luminance (the color's
  luminance times this frame's exposure scale), so the blend does not depend on the scale of the scene's units. The
  scale is the manual one in the push (`exposureScale`) or, with automatic exposure, the exposure buffer the pass before
  wrote, read from the exposure set bound at set 3 as the bloom prefilter and the tonemap read it. A previous
  position outside the image, or a history that holds no frame, gives the current color. The current taps are
  sanitized (NaN as 0, within [0, `s_temporalMaxValue`]) and so is the history sample, so a NaN or infinity in the
  scene never enters the history.
- History (`TemporalTarget`): two `sceneColorFormat` images at the view's extent, made the first frame TAA is on and
  retired through the deferred queue when it turns off, with a set for each written once. Each frame the resolve writes
  one and reads the other, then they swap, and `PostImage::temporal` makes the chain go on from the one just written
  (`postSource`, `postDestination`), so the history needs no copy and the ping-pong image still does not exist. There
  is one pair per view, not per frame in flight: the barriers order a frame's passes after the previous frames' reads.
  The written image goes from UNDEFINED to the attachment layout after its last reads (fragment stage), then to
  shader read for the bloom, the tonemap and the next frame's resolve; the first frame also gives the image it reads a
  readable layout. The velocity images are read in the fragment stage after the prepass's end barrier.
- The history holds no frame (the resolve outputs the current color) in the first frame of a new target, which is the
  first TAA frame, one after a view-extent resize (which builds a new target), and the first frame after
  `View::resetMotionHistory()`, which also restarts the jitter phase. A history is never read before it is written.
- Chain order: velocity prepass, scene (for a view with a [G-buffer](#g-buffer), in the order given there), then post:
  exposure, temporal, bloom, tonemap. The automatic exposure measures
  the scene image before the resolve, which is as good as after it (the resolve keeps the energy of a frame). The
  velocity debug view has no temporal pass.
- MSAA: the resolve works on the scene image, after any multisample resolve. With one sample the jitter alone gives
  the anti-aliasing, and with more it smooths what the samples left.
- Cost: one fullscreen pass over a 3 x 3 neighborhood of the scene image and of depth, five history taps and one
  velocity fetch, plus the velocity prepass, which is an extra pass over the opaque geometry, and two RGBA16F images (16
  bytes a pixel, 133 MB at 4K) on top of the velocity images (8 bytes a pixel).
- Known limits: anything the velocity prepass does not draw (particles, smoke, lines, the grid, 2D, the cloud, the
  crosses and snake pipelines, and what ray tracing draws without a raster twin) has the camera's own motion, so a
  moving one smears or ghosts until the clip catches up, and a transparent effect behind which the history shows
  ghosts; a scrolled texture ([Texture transform](#texture-transform)) has no velocity of its own, its surface being
  still, so history softens a moving one (the `conveyor` belt keeps 68 to 76% of its still sharpness, from a quarter of
  a pixel to 16 pixels a frame; neighborhood clipping keeps it from trailing); a fern whose params the application
  changes between frames is not tracked ([foliage.md](foliage.md)); and a ray traced view is anti-aliased by one sample
  a frame, so its edges settle over the 8 phases.

## Volumetric fog

`FogSettings` (`PostProcessSettings::fog`, off by default) adds height fog lit by the lights, with light shafts where
something shadows them. It is on while `fogActive` holds (enabled, density above 0) and no debug view is shown.
A view without it records no fog pass or barrier, holds no fog image, set or buffer and writes none.

**Volume.** A froxel grid (`FogTarget`, `Fog.h` mirrored by `post/Fog.glsl`, headless test `fog`): at
`FogSettings::detail` `full`, one column per 16 x 16 rendered pixels, rounded up, and 64 slices; at `low`, 32 x 32 pixels
and 32 slices, about an eighth of the froxels, with the same density and brightness. The slices are spaced exponentially in distance from the eye (radial, not view z) from the
near plane to `maxDistance`, cut at the far plane. Two RGBA16F 3D images hold it, one pair per view rather than per
frame in flight, since barriers order a frame's passes after the previous frame's. They are built and retired like the
bloom images, and replaced when the detail changes the grid. The shaders take the slice count from the uniform block
(`range.w`).

**Order.** The draws that blend write no prepass depth, so the fog goes over the opaque scene before them, and each
takes the fog at its own depth. In a view with fog the scene pass is therefore two passes:

1. "Scene" span: the sky, the deferred lighting or the trace composite, the opaque objects, volume surfaces, foliage
   and view-only objects. Color and depth are stored and nothing resolves
   (`RenderTarget::beginOpaqueRendering`).
2. The velocity pass of a view with a G-buffer, which completes the depth the fog reads.
3. "Fog" span: the two compute passes (`FogPipeline`), outside a render pass.
4. "Fogged scene" span: color and depth are loaded (`resumeOffscreenRendering`), one fullscreen triangle applies the
   fog ("Fog apply", `PipelineType::fogApply`), then smoke, particles, tested and x-ray lines and the grid draw with
   their fogged pipelines, then the overlays, and the pass resolves.

A view without fog records one scene pass, with no other attachment operations, barriers or pipelines. The fog is not a
`PostPass`: the chain's planner describes passes that each write a new image from the last one. Automatic exposure
measures the fogged image.

1. Inject (`post/FogInject.glsl`, as `FogInject.comp` or, in a ray traced view,
   `FogInjectTraced.comp`), one thread per froxel, at its center, lit by the
   [light tile](lighting-and-shadows.md#light-tiles) and depth bin that hold that point: extinction is
   `density * exp(-heightFalloff * max(y - baseHeight, 0))`, scattering is that times `albedo`, and the image holds the
   scattered light (rgb) and the extinction (a). Jitter of temporal anti-aliasing does not enter: positions come from
   the unjittered projection.
2. Integrate (`FogIntegrate.comp`), one thread per column, near to far: each slice's in-scatter is integrated
   analytically against its own extinction (Hillaire 2015), `(S - S * exp(-e * dz)) / e`, taken as `S * dz` for a
   small `e * dz`. A texel holds the in-scatter and transmittance up to the far side of its slice.
3. Apply (`FogApply.frag`), one fullscreen triangle over the opaque scene: reads the prepass depth, takes the
   distance to the surface (the far end of the volume for the sky), samples the volume trilinearly at that distance,
   dithered by a quarter slice either way (interleaved gradient noise), and outputs the in-scatter and transmittance,
   which the blend composes as `inScatter + color * transmittance`, keeping the image's alpha. With temporal
   anti-aliasing the noise changes each frame, for the resolve to average; without it the noise stays still, since a
   moving one would shimmer.

**Draws that blend.** Smoke, particles, tested and x-ray lines and the grid have a second fragment shader each
(`*Fogged.frag`, sharing a body with the plain one), bound where `RenderInfo::fogSet` is set, so a view without fog
binds no fog set and pays nothing. Each samples the volume once, at the distance its own fragment's depth stands for
(`post/FogSample.glsl`, which `FogApply.frag` reads through too), without dither: the volume filters linearly. An
alpha blended one composes as `color * transmittance + inScatter`; an additive one as `color * transmittance`, since
what it adds to holds the in-scatter already. A new blending draw in the scene pass needs such a variant, or it shows
unfogged.

**Lighting.** Each froxel evaluates the point and spot lights that the [light
tile](lighting-and-shadows.md#light-tiles) and depth bin of its sample point hold, the lights without a range and the
directional lights. The view's tiles are built to hold every sample point (`coveringRayDistances`), so moving the
points means changing that too. A light in range costs its attenuation, a Henyey-Greenstein phase value and, when it
casts, one comparison sample (a directional light in the cascade blend band takes two) or, ray traced, one shadow ray.
Attenuation and the spot cone are the surfaces' own (`SceneLighting.glsl`), and so are a raster view's shadow lookups,
with the filter radius taken as 0 (one hardware 2x2 sample instead of 16 taps; the volume's trilinear filtering
softens the rest) and the direction to the light as the normal of the shadow bias. A light scatters `color * diffuse *
pi * phase`, the irradiance its diffuse intensity stands for ([light units](lighting-and-shadows.md#light-units)). A
light's `ambient` term does not scatter. Surfaces have no sky ambient (their ambient is each light's `ambient`), so
the fog's ambient is the mean of the view's sky gradient over 16 directions times `ambientIntensity`, computed on the
CPU into the uniform block (`fogSkyAmbient` in `Fog.h`, from `skyGradient` in `Sky.h`, which mirrors
`common/SkyModel.glsl`). The sky's disc and stars are left out: the disc stands for a light the application has, which
the fog scatters by itself.

**Ray-traced views.** The fog shadows with rays, as traced surfaces do: `FogInjectTraced.comp` casts one shadow ray
query per froxel and light that casts shadows, against the frame's TLAS (`rayTracing/ShadowRay.glsl`, the surfaces'
own test), and samples no map, so a traced frame renders none. Its pipelines, with and without alpha cutouts, are
created on first use. Like traced surfaces, the fog has no shadow range, shadow distance or map limit, so it matches
raster fog within them. Its shadow edges are unfiltered at the froxel, and foliage and clouds cast no shadow in it. A
view with directional shadows off keeps them off in its fog (`ambient.w` of the uniform block). When ray tracing is on
but nothing was traceable, the raster inject runs and reads every light as lit, since no maps are lent.

**Cost.** At 3840 x 2160 the full grid is 240 x 135 x 64, about 2.1 million froxels, and the two volumes about 33 MB;
the low one is 120 x 68 x 32, about 4 MB. On an RTX 3070 Ti over a 980 x 515 view with a sun and two other lights, the
"Fog" span took 0.27 ms at full and 0.027 ms at low. The inject cost grows with the froxels times the lights near
each, each casting one adding a ray where traced; apply is one volume sample and one blend per pixel. The scene image
needs no usage a view without fog would not give it.

Fog reads the depth of the whole [velocity prepass](#velocity-buffer), so a fog view pays for all of it even when
nothing else wants velocity: an extra raster pass over the opaque geometry that also writes the RG16F velocity, the
previous-transform uploads, and the two images (8 bytes per pixel). In a traced view it is the only raster pass over
the whole opaque geometry. A depth-only variant of the prepass is a possible follow-up.

**Known limits.**

- What is drawn with the opaque scene but writes no prepass depth (crosses, the snake, and clouds when traced) is
  fogged at the distance of the opaque surface behind it, or at the volume's far end against the sky.
- Overlays (outlines, on-top lines, 2D and text) are drawn over the scene and take no fog.
- With MSAA the apply draw gives a silhouette pixel the one depth of the single-sample prepass, so an edge between a
  near and a far surface gets one amount of fog. Temporal anti-aliasing partly hides it.
- There is no temporal reprojection of the froxels, so a shaft's edge is as sharp and as aliased as the grid.
- In a ray traced view, foliage and clouds cast no shadow in the fog.

## The scene set

- Every pass that draws render objects reads them from the per-frame scene set (set 0): an object table, one
  `ObjectData` (model and normal matrices, texture transform, alpha cutoff, picking id; `ObjectTable.h`,
  `shaders/common/SceneData.glsl`) per render submission in submission order, followed by one per `renderOutline`
  submission, then one per volume surface submission ([volume-surfaces.md](volume-surfaces.md)).
- The table is a persistently mapped storage buffer per frame in flight (grow-only, power-of-two, retired through
  the deferred queue when replaced), next to the camera view and projection in a uniform buffer and a draw-slot
  buffer (`DrawSlots`, binding 2; same persistently mapped, grow-only policy). `ObjectTable` owns all of them; the two
  storage buffers are `MappedStorageBuffer`s, as the light buffers are.
- `Renderer3D::updateSceneData` writes all of them once per frame before the first pass, since a buffer can't be
  replaced once commands using the set are recorded. The camera and [sky](#sky) uniforms are the exception: they
  hold the current view's, recorded by command per view. The draw slots of the
  [kept shadow lists](#draw-lists-sorting-and-culling) are written only where the frame's buffer lacks them.
- The table is write-combined memory, so nothing reads an entry back.
- A render submission's entry, bounds and sort key are computed again only when its slot changed (`SlotChanges.h`,
  headless test `slotChanges`): its object's `Revision` (raised by the setters that change what is drawn), pick id,
  pipeline, scene entry or having levels of detail differs, or its texture scrolls. A visited slot that is unchanged
  costs a compare; which slots are visited is `SlotVisits` ([Submitting objects](#submitting-objects)).
  Each frame in flight's copy of the table is written where it is behind the slot's last change, by the frame it was
  last written in (`ObjectTable`, forgotten when its buffer is replaced). The cut-out list and the
  [sorted orders](#draw-lists-sorting-and-culling) of the object lists are brought up to date only after the number of
  slots, a submission's level of detail, or what they hold of some slot (`SlotContent`: its object, sort key, cutout or
  scene membership) changed, a pipeline's order also after its slots or their parameters did, so a moving or scrolling
  object changes none of them. Each such slot is marked (`markSlot`, new slots by `beginFrame`) and `sortDrawCandidates`
  takes the marks once a frame; a write that threw marks no known slot, which counts for all of them. A slot whose box is
  another than before is marked apart, for the [kept shadow lists](#draw-lists-sorting-and-culling), which alone depend
  on bounds. Outline and volume surface entries are written every frame.
- The render submissions' entries, with their bounds and sort keys, are filled on the `JobPool`'s free workers and the
  frame thread (`parallelRanges`), each piece touching only its own slots and their objects' scroll and transform
  history. What depends on order (the cut-out list) follows on the frame thread in slot order, as does noting texture
  demand once the workers have found it
  ([Texture residency](resources.md#texture-residency)). A list that holds one object more than once is filled by the
  frame thread alone, as its slots share that state (`SubmittedObjects::hasDuplicates`). Each frame that splits this,
  the [level of detail choice](#levels-of-detail), the demand walk, a list's culling or a shadow map's test allocates
  the parallel loop's state and jobs (above the grains in `Renderer3D.cpp`).

## Submitting objects

- The frame's render object submissions are arrays by slot in `SubmittedObjects` (no Vulkan, no object read through;
  headless test `objectSubmission`): the objects, their pipelines, view masks and parameters, the scene entries and
  what the traced lists take of them, each pipeline's slots and the pick ids (`PickList.h`). They keep their storage,
  so a steady frame allocates nothing.
- `renderObject` and `renderPickableObject` add one submission and take a share of the object, held until the frame's
  lists are cleared. `Renderer3D::renderObjects` adds a span of `ObjectSubmission` through the same
  `SubmittedObjects::add`, so both give the same lists, and takes no share: it touches no reference count or object,
  and no hash table of objects while the list repeats the last frame's, all different. It validates every one before
  adding any (`validateSubmissions`).
- While it names borrowed objects the renderer holds `AssetManager`'s released render objects
  ([Running out of memory](resources.md#running-out-of-memory)). A batch's are shared, so this does not concern them.
- `renderRiggedObject` adds one submission for each part of a [rigged object](resources.md#assetmanager) in one call of
  `SubmittedObjects::add`, with one flag for all, and the renderer shares the rig until the lists are cleared.
  `renderRiggedOutline` gives the parts one mask value, so the [outline](#outlines) runs around the whole. A skinned
  mesh is one more part ([skinned rigs](#skinned-rigs)).
- A retained batch (`ObjectBatch`, filled once, edited by stable handles, drawn with `Renderer3D::renderBatch`) makes a
  still scene's submission free. The batches' entries lead every list, in the order the batches were submitted, then
  the frame's other submissions: the same lists as submitting the entries first, afresh (but for the order pipelines
  draw in, which follows their first use). Entries draw in the order added; `update` keeps an entry's place.
- `clear` cuts the lists back to that leading part instead of emptying them, and `SubmittedObjects::finish` compares
  the batches' revisions (each names exact contents) and whether picking is on with what the part was built from. Equal:
  no entry is visited. Different: the part is built again from the batches, and the other submissions are appended
  again behind it, their pick ids and the volume surfaces' moved by the change in the batches' number of ids.
  `RenderingManager` calls it before anything reads the lists and before the picking readback sets flags, so an edit
  made after it (from a pick callback) shows in the next frame.
- The kept part holds a share of each of its objects until it is built without it, so an entry removed or a batch
  dropped leaves no list naming a destroyed object. Its membership is kept apart from the other submissions', so those
  changing visits no batched entry; an object in both has one scene entry, the batches', whose traced view mask the
  others widen until `clear`.
- The table write visits, of a batch's slots, only those that may differ (`SlotVisits.h`, headless test
  `slotChanges`), and every slot after them. An object the batches hold is told its slot when the kept part is built
  and marks it at each change of its revision (`MarkedRevision`, `utilities/ChangeMarks.h`: a bit per slot, set from
  any thread). A visit also asks for the slot again: in the other copies of the table after a change, and in every
  copy's next write while its texture scrolls or its previous model is still changing. So still batched objects cost
  nothing here, whatever their number.
- Every slot is visited when something no object marks may differ: the kept part was built again, an object is behind
  more than one slot, level of detail was turned on or off or a model gained or lost levels
  (`Model::getLevelCountChanges`), the copy's buffer is new (the previous models' too, so also when velocity comes
  back), or the last write did not finish (which every copy then makes up for). A new input of a slot's entry, key,
  bounds or `SlotTexels` that the revision does not tell must join these, or be part of the revision.
- The [level of detail choice](#levels-of-detail) still walks every slot when a slot has levels (`LevelScales`), and
  texture demand when the frame notes it.

## Skinned rigs

- `SkinningPass` (`renderer3D/skinning/`) writes the vertices of each skinned rig in its pose once a frame, into the
  rig's own vertex buffer, with the compute shader `skinning/Skin.comp`. Every pass and view then draws that buffer, so
  shadows, picking and outlines follow the pose at no further cost.
- Only rigs that are drawn or outlined, that took a new pose since they were last skinned, and that the frame can show
  are dispatched; a frame without one records nothing. The joints' matrices and the shape keys' weights go into one
  mapped buffer per frame in flight.
- It runs on the graphics queue, in the offscreen command buffer, so a barrier each side is all its synchronization and
  one vertex buffer per rig serves every frame in flight. A pass that reads the vertices at another stage has to be
  added to both barriers (`m_readerStages`). Synchronization validation does not see accesses through device addresses,
  so it does not report one that is missing.
- The shader takes buffers by device address, which every Vulkan 1.3 device supports, so it needs no descriptor sets.
  `Skinning.glsl` is its math, which the `riggedModelImport` check holds to `skinVertex`.
- Shape keys move a vertex before its joints do, in the same dispatch (`SkinShapes.glsl`, held to `shapeVertex`): each
  vertex adds up its own range of deltas, so what they cost is how many deltas the mesh has, whichever weights are not
  0. A rig whose weights are all 0 skips them. On a GeForce RTX 3070 Ti, 50 shapes that each move 450 vertices add 0.2 ms
  to skinning 200 characters. New weights count as a new pose for all that follows.
- A rig whose skin was loaded with a `smoothingReach` is smoothed in the same dispatch (`SmoothingMath.glsl`), unless
  `RiggedObject::setSmoothed` turns it off: a vertex near a joint is a sum over the parts that [loading worked
  out](resources.md#assetmanager), plus what smoothing took from it at rest, turned with its joints. So is what shape
  keys move, which is not smoothed. Other vertices go the plain way, and a rig that is not smoothed only tests one flag. It
  rounds joints whose weights change abruptly and keeps twisted limbs from thinning. Joints with smooth weights lose a
  little volume in a bend, which is why it is off unless asked for.
- Before a vertex is written, its last position is still there: how far it moved goes into the 16 bytes `Vertex` pads
  with, so the [velocity buffer](#velocity-buffer) needs no second copy of the vertices. The velocity and G-buffer
  pipelines of plain objects read them at locations 3 to 5 (`SkinMotion.glsl`), for objects with `s_objectSkinnedFlag`
  only, as in other models they hold anything. The curtain pipelines, which place vertices themselves, do not.
- `SkinHistory` (`utilities/`, headless test `velocity`) tells when to write. A rig that was not drawn the frame before
  did not move. What the vertices of one that keeps its pose say is out of date from the next frame on, so its
  `s_objectSkinnedFlag` is cleared, which writes no vertex.
- `setPose` and `setShapeWeights` only keep what they are given. A rig shows it from when the renderer has it take it
  (`SkinningPass::takePoses`, on the `JobPool` too), before anything in the frame reads bounds or matrices, so its
  parts, skin, bounds, shadows and BLAS are always of one pose where they show.
- A rig that no view can show, itself or by its shadow, takes its pose but is not skinned and its BLAS not refitted
  (`RigVisibility`, chosen in `updateSceneData` by the frame's own cameras and lights, headless test `rigVisibility`).
  It is skinned in the frame in which it can show again, as one that did not move. Until then its vertices hold an older
  pose, which shadow maps and the TLAS still contain, so the box that is asked about holds both poses, half its diagonal
  larger on each side. It keeps its level of detail as long, and may come back at the next one to what it would have
  had, as if it had not been drawn. No view mask is looked at. A new way for a picture to show what is outside its view has to join
  `gatherRigVisibility`: lights with a shadow map count, or while rays are traced all that cast shadows, and everything
  is skinned with a mirror, glass or volume surface in a traced scene, with a rig drawn by a pipeline that displaces
  vertices, and with more than 64 positional and directional lights that reach the views. While rays are traced the
  views are wider by how far a shadow ray can be lifted off a coarse level (`addLiftedView`).
- `EngineConfig::Rendering::poseUpdateRate` and `RenderingManager::setPoseUpdateRate` (`PoseUpdateRate.h`) have rigs
  with a skin that look small take a pose only every few frames; off by default, when each takes every pose. The size is
  that of the whole rig in the view where it is largest, by the views of the frame before. Rigs take turns in the order
  they were made in (`PoseTurns`, headless test `poseTurns`), which spreads the cost over the frames. Where a rig is
  changes in every frame, and the velocity of a frame in which it takes a pose is that of the whole step.
- A skin has [levels of detail](#levels-of-detail) if it was loaded while they were on. `SkinningPass` chooses one for
  each rig before anything reads its triangles: the coarsest that looks the same in every view, which is then the one
  that is skinned, drawn, shadowed, traced and picked. Its `Model` has it as its finest resident level
  (`Model::setPosedLevel`), which everything that reads triangles follows already. The skin's vertices are in the order
  of its levels, the coarsest first ([resources.md](resources.md#assetmanager)), so a level is skinned by writing the
  first so many of them. `PosedVertices` (`utilities/SkinHistory.h`) tells how many are up to date and how many of those
  can say how far they moved: what a finer level adds has no velocity for a frame.
  A level's error grows with the rig's scale, but not with that of a bone in the pose: one that is scaled up a lot
  shows its level sooner.
- On a device that ray traces, each rig also has a BLAS over its vertices, made with its model. In a frame that traces,
  `SkinTracer` refits those of changed poses in place, before the TLAS is built, and hit shaders read the same
  vertices. A refit keeps the tree of the pose it was built in, so after 60 of them it is built again, about a sixtieth
  of the changing rigs per frame (`BlasRefits`, headless test `blasRefits`). So is one whose level changed, at once.
  Builds of one frame share up to 16 MB of scratch memory and go in batches past that. While nothing is traced no BLAS
  is touched, and the next traced frame catches up.
- When a frame is abandoned after it recorded skinning, its writes never ran, so every rig is skinned and its BLAS built
  again when next drawn (`SubmissionWatch`).
- The budget for 200 characters of 9,975 vertices and 18,816 triangles that all change their pose is 5 ms of GPU time a
  frame where rays are traced, and 1.5 ms where not, on a GeForce RTX 3070 Ti. Measured by `walkingCrowd --script
  --frames 800 --whole` (add `--budget 5`, or `--raster --budget 1.5`, to have it fail), in average milliseconds and
  in full detail:

  | Of 200 | Skinning | Skinned BLAS | Posing in the app (CPU) | All CPU work |
  |--------|----------|--------------|-------------------------|--------------|
  | none move | 0 | 0 | 0 | 0.6 |
  | 1 moves | 0.01 | 0.10 | 0.004 | 0.7 |
  | 50 move | 0.24 | 0.85 | 0.08 | 1.1 |
  | all move | 0.96 | 2.68 | 0.31 | 2.5 |
  | all move, with 200 bones each | 0.88 | 2.63 | 1.51 | 6.5 |

  Smoothing all 200 adds 0.06 ms to skinning, and 0.4 ms to the 4.8 ms of 1,000 characters (`--smooth`). Bones cost
  the CPU, vertices and triangles the GPU. What makes a larger crowd cheaper is to have those far away in less detail,
  which is on by default, and take fewer poses, here every 8th at most (`--full-rate 400 --slowest 8`). The GPU's frame
  in milliseconds:

  | Characters | Full detail (`--whole`) | Full detail, fewer poses | Levels | Levels, fewer poses |
  |------------|-------------------------|--------------------------|--------|---------------------|
  | 200 | 4.5 | 2.3 | 1.4 | 0.8 |
  | 1,000 | 20.1 | 6.8 | 3.2 | 1.5 |
  | 2,000 | 39.5 | 11.6 | 6.4 | 2.9 |

  Characters that nothing shows cost little more than their pose on the CPU. Of 1,000, seen from their middle by a
  camera that turns once around (`--script --count 1000 --turn --frames 750`), skinning takes 0.5 ms where all would
  take 1.2, and the BLASes 1.7 instead of 3.4; in full detail (`--whole`) 2.2 instead of 4.9, and 6.2 instead of 13.2.
  Without rays (`--raster`), where the shadow maps' bias and filter make the sun show some more, skinning takes 0.7.

## Texture transform

- A `RenderObject` has a texture offset, scale and scroll speed: the object's texture and specular map are sampled at
  `uv * scale + offset + scrolled` (`RenderObject::setTextureOffset` documents which pipelines follow it). It is four
  floats in the object's `ObjectData` (and `MeshInfo` for rays): no pipeline, descriptor or geometry change, and draws
  stay instanced across objects with different values.
- `shaders/common/TextureTransform.glsl` holds the one formula. Raster applies it in the vertex shaders (the scene
  pass, the G-buffer, the textured plane's velocity, cut out picking and outlines), so fragments pay nothing and the
  derivatives are scaled with it; `magnifyWhirlMosaic` applies it where it samples. Traced hits transform the
  interpolated coordinate and scale the gradients that pick the mip level (`HitGeometry.glsl`). A pass that
  starts to sample an object's texture goes through the same include.
- The engine accumulates the scroll (`utilities/TextureScroll.h`, headless test `textureScroll`): at each submission
  `Renderer3D` adds the speed times the time since the last one, on the frame's one clock (the foliage's, taken by
  `createNewFrame`), so all views and passes agree and more submissions add nothing. The distance is kept in double
  precision within two texture repeats (`s_textureScrollWrap`), which repeating and mirrored samplers cannot show.

## Draw lists, sorting and culling

- Scene membership is decided per submission by its pipeline. A submission with a view-only pipeline
  (`isViewOnlyPipeline`) is drawn by its pipeline, picked and outlined, but is never in the shadow maps or the TLAS. A
  scene submission is its object's scene entry the first time the object is submitted in a frame (`SceneMembership`, an
  open addressing pointer set reused every frame, so no allocation in a steady frame; it notes view-only submissions
  too, which tells a repeated object). While a frame's list repeats the leading objects of the last one, which were all
  different, `SubmittedObjects` knows the answer without it; the first submission that differs has the ones before it
  enter the set too. Only scene entries are cut into the shadow lists, set the cascades' depth range and become TLAS
  instances, so an object submitted with several pipelines casts one shadow and has one instance, and one submitted
  with `object` and a view-only pipeline is one scene entry. A TLAS instance carries only the object's model, matrix
  and material, never the pipeline, so there is nothing for two scene submissions to disagree on; the first one fixes
  its place in the list.
- Each pass draws from its own list, sorted so equal keys are adjacent: shadow maps and plain picking by model; the
  main pass per `PipelineType` by [parameters](#pipeline-parameters), material then model (view-only pipelines use the
  same lists) and its volume surface
  chunks nearest first (`sortRunsFrontToBack`, so the early depth test rejects hidden chunk fragments before the lit
  shader runs; each chunk is its own draw, so the order merges nothing); alpha-tested picking by material then model;
  [cut-out](#alpha-cutout) submissions after the others, by material then model in every list, the shadow ones too;
  the outline mask by mask value then model, opaque outlines first and then the alpha-tested ones by mask value,
  material and model (so where outlines of different colors overlap, an alpha-tested one is drawn over an opaque one).
- A view's pipeline, volume surface and outline lists, and the picking lists, leave out the submissions whose view mask
  does not include that view; the shadow lists go by the light's mask instead ([View masks](#view-masks)).
- The lists are culled against the view they are drawn from, using each submission's world bounds (`Model::getBounds`
  under the model matrix, computed with the object table): scene and outline lists against the camera, picking lists
  against the pixels around the cursor alone; the list of each spot light with a shadow map and each directional light
  with one against its own view-projection; the six face lists of each point light with a shadow map
  (`buildPointShadowRuns`) against its shadow range (`intersectsSphere`) and then the face's frustum. Pipelines that
  displace or emit geometry (curtains, snake, crosses; `cullsByBounds` in `Renderer3D.cpp`, default off) aren't culled
  in the scene pass.
- The submissions' boxes are also joined in blocks of `s_blockSlots` consecutive slots (`SlotBlocks.h`, headless test
  `slotBlocks`). A view's culled lists and a directional cascade's list ask them first: where the frustum touches no
  block the order is not walked at all. Otherwise every slot's own box is tested, as asking its block before costs more
  than it saves. A block is refused only when all in it would be (the header argues it; a box with a value that is not
  finite leaves its block always touched), so the lists are those of testing every box. The table write marks the block
  of a slot whose box or scene membership is another, and once all slots are written the marked blocks, those that
  gained or lost slots, or all after a write that threw, are fitted again, on the workers when many. A block also keeps
  the box of its scene entries, and their union is the directional cascades' caster bounds while a light leaves no view
  out.
- Each view's particle systems are culled in `ParticlePipeline::render` and `recordSort` against that view's frustum,
  by the system's `getWorldBounds` (see [resources.md](resources.md)); the lists above are not involved.
- The main pass's and the directional cascades' object lists, and every list's volume chunks, are cut from orders
  sorted once for all views with the lists' own comparator (`sortDrawCandidates`, `drawsBefore`); the point and spot
  light lists are cut from the cascades' order too (below). The outline and picking lists of render objects are sorted
  by `buildDrawRuns` each time.
  - The object orders are kept (`DrawOrder.h`, headless test `drawRuns`), one of the scene entries for the shadow maps
    and one per `PipelineType` of its submissions, each with the run every slot belongs to (`RunGroups`). After a content
    change ([the scene set](#the-scene-set)) an order that was up to date at the take before puts only the marked slots
    in place again (`SlotOrder::merge`): it drops them and the slots past the count, sorts the items of those that belong
    to it, finds the place of each by search (a kept slot's item is its run's keys and the slot) and copies the stretches
    between, so the cost is one pass over the order and a sort of what changed.
  - An order is sorted whole when it missed a take, no slot is known for a change, more than one in `s_mergeShare` of
    its slots changed, or, for a pipeline's, its slots or their parameter indices differ from those it was sorted from.
    A sort starts in the last order, which is found sorted while no key changed. The order is total, so a merge, a sort
    and where a sort starts all give the same result.
  - A list is then cut with no sort (`SlotOrder::cut`): the workers test each slot in order (view mask and frustum,
    or the cascade's tests), and one walk writes the slots that passed and starts a run where the group changes. The
    result is what `buildDrawRuns` gives for their items. Such a frame allocates only what the parallel loop does.
- The object lists of the point and spot light shadow maps are kept between frames (`KeptShadowLists.h`, headless test
  `keptShadowLists`), so that their cost follows what changed. A frame still walks every slot for the view masks while
  a light leaves a view out, and for the cascades' caster bounds of a directional light that does, and builds the volume
  surface lists.
  - A map holds one byte per slot: the faces whose list would have the slot (light mask, range sphere, small caster
    test, face frusta). It is computed again, on the workers too, for all slots when the map's `ShadowListKey` differs
    (position, range, view-projections, light mask, texel size, `minCasterTexels`) or it missed a write, and otherwise
    only for the slots marked since the last one: another box, another view mask (`CasterViewMasks`) or a new slot. A
    table write or a list write that did not finish computes everything again. The bytes of a map that is gone are kept
    for the next one at its place.
  - A map's lists are put together again only when a slot joined or left a face or is gone from one, or when the
    content or level of detail of a slot in one of its faces changed (`SlotChanges::getTaken`; a scrolling texture
    changes none). So a caster that moves within its faces costs its test alone, and an object that no light reaches
    builds no list. A map that lacks more than the last take's slots is put together as well. Each list is a
    subsequence of the scene entries' order, cut by one walk over it with the run of each known beforehand
    (`RunGroups`). A kept run holds `Model` and `Material` pointers that its slots still hold, as anything else is a
    change of content.
- Their slots are the first of the draw-slot buffer, map after map, point lights before spot lights, and nothing else
  writes there. A frame in flight's buffer is written only where it lacks a list: one built again, one moved by an
  earlier map's new length, or all of them after the buffer was replaced. The volume surface lists of the same maps
  follow and are built every frame.

## View masks

- A submission is drawn in every view unless the application gives it a `ViewMask` (`ViewMask.h`, header-only, headless
  test `viewMasks`): the last parameter of `renderObject`, `renderPickableObject`, `renderOutline`,
  `renderVolumeSurface`, `renderParticleSystem`, `renderLine` and `renderAxes`, `LightingManager::renderLight`, and
  `DebugStyle::viewMask` for the shapes. A default mask includes every view, so a caller that passes none is unchanged. A mask is a set of 32 view slots: `RenderingManager`
  gives each new view the lowest slot no live view holds (`chooseViewSlot`), `View::getViewMask()` names it alone, and
  `ViewMask::all().without(mask)` and `|` build the rest. A destroyed view's slot is reused by a later view, so don't
  keep its mask; `destroyView` takes it out of the masks of the lines kept for a lifetime (`Renderer3D::forgetView`),
  dropping a line left with no view, while lines kept for every view stay so.
- A mask decides what a view draws, picks and outlines. A submission is in a view's lists when its mask includes the
  view (`includes`): `buildPipelineRuns`, the view's volume surface list, its outline lists, the particle systems
  (`ParticlePipeline::render`) and the picking lists against the picking view. Debug lines carry their mask in
  `LineInstance::viewMask` and `Line.vert` rejects the ones the view's `RenderInfo::viewMask` (a push constant) does not
  include, so a timed line keeps its mask for its lifetime. `viewOnlyDrawsTestDepth` counts a view's own particle
  systems and lines only.
- A view is lit only by the lights whose mask includes it. A light's entry carries its mask and the camera block the
  view's, and every shader loop over lights compares them (`lightsView` in `Lighting.glsl`): surfaces forward and
  deferred, the special object pipelines, foliage, smoke and fog. The light tiles are built per view, so they list
  only its lights and a tile walk tests nothing.
- A caster shadows a light when the two masks share a view, and every caster shadows a light that keeps the default
  mask (`shadowsLight`, `ViewMask.h`): an object left out of a view still casts its shadow there, while a light that
  leaves a view out is not shadowed by what only that view draws. Only the slots of live views count (`shadowMaskOf`):
  the others are in every mask made with `without()`. An object's mask here is that of all its scene
  submissions together. The point and spot lists, shared by the views, and the directional cascade lists and caster
  bounds, per view, apply it; a view a directional light does not light fits no cascades for it. A light in no
  rendered view takes no shadow map, and a view a light does not light does not count toward its
  [impact](lighting-and-shadows.md#which-shadows-matter).
- Smoke systems, sword ferns, the cloud and 2D take no mask and are drawn in every view. The grid is a setting of the
  view, not a mask.
- Ray tracing shares one TLAS between views and lights, so rays tell what they may meet by the instance mask's 8 bits
  (`RayViewClasses.h`). View classes take bits from 0 up, at most 7. `Renderer3D::updateSceneData` groups the rendered
  views that no traced submission tells apart into one class (`RayViewClasses::assign`; with default masks all views are
  one class, bit 0), a view's rays take its class bit as their cull mask (the camera block's `cullMask`, then
  `payload.cullMask` for the secondary rays), and an instance's visibility is the class bits of the views its mask
  includes, joined over all the scene submissions of its object (`SceneMembership::admit` returns the object's entry
  index). Foliage and the cloud are seen by every class. Views past the 7th class share the last bit, so they see each
  other's submissions, with one warning.
- Light classes take bits from 7 down and follow the shadow rule above: light masks that the same submissions shadow
  share a class. A light of no rendered view takes none (`tracedShadowMask`). Class 0, bit 7 (`s_shadowCasterInstanceMask`), is shadowed by every caster, so with default light masks
  it is the only one. A caster's instance has the bits of the classes it shadows, and each light entry carries its
  class's bit as the cull mask of its shadow rays (`packShadowIndex`, `shadowCullMaskOf`), which
  `LightingManager::setShadowCullMasks` writes. When the view classes leave no bit for a light class, its lights use
  bit 7, so every caster shadows them, with one warning.
- Hits are lit only by the lights of the view they are traced for (`litAtHit` in `rayTracing/HitLights.glsl`, which
  tests the lighting set's camera block): the cull entries and the light hierarchy are shared by the views.

## Draw runs

- The sorted slots of every list are written one after another into the draw-slot buffer, and each run of equal keys
  (`DrawRun`, `DrawRun.h`) is one instanced `drawIndexed` whose `firstInstance` is the run's offset there, binding the
  vertex and index buffers once per run and a material only when it changes.
- The vertex shaders read `objects[drawSlots[gl_InstanceIndex]]` (`objectSlot()` in `SceneData.glsl`; a geometry or
  fragment stage that needs the object takes the slot as a `flat` varying).
- So no pass rewrites a per-object buffer or rebinds a per-object set, and draws within a pass are no longer in
  submission order (the pipelines don't blend, so only exact depth ties can change).

## Levels of detail

- A model of `s_minModelLodTriangles` or more triangles is drawn with fewer the further away it is. Its levels are
  index lists over its own vertices, each about half the one before, with an error in the model's units; making them is
  described in [resources.md](resources.md#levels-of-detail). Level 0 is the model as imported, drawn until the others
  are ready.
- `EngineConfig::Rendering::levelOfDetail` and `RenderingManager::setLevelOfDetail` (`LevelOfDetail.h`) set how many
  pixels the error may cover (`pixelError`, default 1; more is coarser sooner) and the finest level drawn
  (`finestLevel`, for weak hardware). A pixel error of 0 turns levels off: none are made, every model is drawn whole,
  and an object costs nothing for it.
- `Renderer3D::selectLevels` chooses one level per object and frame, before the draw lists are built: the coarsest
  whose error, scaled by the longest axis of the model matrix, covers less than `pixelError` at the point of the
  object's world bounds nearest the camera, in every view. That includes the views whose mask leaves the object out, as
  the shadow maps hold every submission and its shadow can fall into them. An outline counts only in the views that
  draw it. The math is `utilities/LodSelection.h` (engine independent, headless test `lodSelection`): squared errors
  against a squared allowance, so no square root or division per level. A camera inside the bounds allows no error, which gives level 0 or `finestLevel`.
- The measure takes the object at the middle of the view: an error seen at an angle to the view direction covers up to
  1 / cos^2(angle) times as many pixels, twice as many at 45 degrees. It is the simplifier's estimate, not a bound.
- The choice reads arrays by slot (box, view mask, scale, pipeline, model) and of the object only its `LodState`, and
  runs on the `JobPool`'s free workers and the frame thread (`chooseSlotLevels`, `SlotLevels.h`, headless test
  `lodSelection`), in every frame with levels, as objects and cameras move in most. Every submission and outline of an
  object allows before its first select, whose level the later ones get: the outlines allow first, and select last, on
  the frame thread; a submission does both on its worker. A list that holds an object more than once is chosen by the
  frame thread alone, in two passes. What the slots share is folded: the models'
  [demand](resources.md#geometry-residency) and the count of coarser objects.
- All views, passes and shadow maps of a frame draw an object at that one level. The passes of a view would z-fight
  otherwise, and the shadow maps, which the views share, would cast one level's shadow on another's surface: the
  [shadow bias](lighting-and-shadows.md#shadow-bias) is sized for a map's texels, not for the distance between two
  levels. An object near one view is therefore drawn in detail in all of them.
- An object goes to a finer level at once and to a coarser one only when its error is `s_lodHysteresis` times smaller
  than it has to be, so one at a boundary does not switch back and forth. The level it had is kept on the object
  (`RenderObject::getLodState`), and counts only if the object was drawn in the frame before.
- The level is part of a draw's sort key and of `DrawRun`, so instances are drawn together per model and level.
- Pipelines whose draws displace or emit geometry (those not in `cullsByBounds`) require the model itself
  (`LodState::requireWhole`), and so do a view without area, a model matrix that scales to nothing and values that are
  not finite: level 0 whatever `finestLevel` is. The [picking pass](mouse-picking.md#how-a-pick-is-made) always draws
  level 0 too, and rays meet it, but for [skins](#skinned-rigs): BLASes, hit shaders and the static shadow BLAS know
  no levels ([ray query shading](#ray-query-shading) says how the two meet).
- "Level 0" is the finest level the GPU holds where memory is short, for all of these alike, and an object given a finer
  one is drawn at that ([geometry residency](resources.md#geometry-residency)).

## Two-sided objects

- `RenderObject::setTwoSided` draws both faces of an object's triangles, a back face shaded with its normal turned
  toward the viewer. The front is the counter-clockwise side, which the vertex normals point to.
- Raster passes use a second variant of each pipeline (`hasTwoSidedVariant`), with no culling and with
  `shaders/common/TwoSided.glsl` compiled in. `DrawItem::variant` sorts a list's two-sided runs after its one-sided ones
  and `bindGraphicsPipeline` switches between the two, so a frame with nothing two-sided records the commands it would
  without the option. The variants are built at startup with the rest.
- A mirroring model matrix turns the winding around on screen, so the object table marks a mirrored two-sided object
  (`ObjectFlags.h`) and the vertex shaders hand its normal on reversed. Rays take facing from object space and need
  nothing.
- The curtain pipelines compute a normal facing +z, which a two-sided sheet turns to the side its mesh normals are on.
- Traced, the object's TLAS instance disables facing culls (`eTriangleFacingCullDisable`) and its `MeshInfo` carries
  `meshTwoSidedFlag`. A back face hit of it is an ordinary surface, not a way out of glass. With `refractivity` above 0
  it is a sheet with no inside: the ray goes on unbent (`passSheet`), blended by that share, and stays inside or outside
  glass as it was; the index of refraction is ignored. Ray query shading holds this as the `twoSided` feature.
- One-sided objects are unaffected when traced too: their shadow rays hit both faces as they always have, so a
  one-sided sheet casts a traced shadow from behind and no raster one.

## Alpha cutout

- `RenderObject::setAlphaCutoff` cuts out the texels of an object's texture with less alpha; the setter documents the
  range and that only `object` submissions follow it. `appliedAlphaCutoff` (`PipelineTypes.h`) is that rule, so every
  pass asks the same question, and it gives `texturedPlane` its fixed 0.5.
- Color, velocity and shadow passes use further variants of the pipelines in `hasAlphaCutoutVariant`, each one-sided
  and two-sided (12 pipelines, built at startup), with specialization constant 1 (`shaders/common/AlphaCutoff.glsl`).
  `DrawItem::variant` also sorts cut-out runs last and splits them by material, shadow runs too, since they sample it;
  the pipeline switches and the material binds only happen in a list that has one. The other pipelines keep early depth
  testing, and their shadow draws read positions alone.
- Picking and the outline mask reuse `texturedPlane`'s alpha-tested pipelines, which draw both sides, and discard the
  back faces of a one-sided cut-out themselves (`renderObject/CutoutPixel.glsl`).
- Traced, the object's TLAS instance is `eForceNoOpaque` and its `MeshInfo` carries the cutoff. `object.rahit` (ray
  tracing pipeline) and the candidate loops of the ray queries (first surfaces, shadows, reflections, refraction and
  `isTouched`) sample with the gradients a color hit would use and pass the ray through a clear texel. Ray query shading
  holds this as the `alphaCutouts` feature, so a frame without one forces its queries opaque as before. The ray tracing
  pipeline is built once, and its shadow queries always allow for candidates. A shadow ray's cone keeps the width it
  has at the shaded surface.
- A cut-out caster stays out of the [static shadow BLAS](#ray-tracing), whose triangles are opaque.
- Limits: coverage is per fragment, with no alpha to coverage, so edges alias under MSAA. A distant cut-out samples
  smaller mips, whose averaged alpha crosses the cutoff differently, so thin parts thicken or vanish. The color of clear
  texels does not reach the [smaller mips](resources.md#making-the-levels), but filtering within a level still bleeds it
  into the edges unless the image dilates its colors into them.

## Pipeline parameters

- A pipeline with settings has a parameter struct (`PipelineParameters.h`, header-only, headless test
  `pipelineParameters`) that the application passes to `renderObject` or `renderPickableObject` for that submission;
  without one it draws with the pipeline's defaults, and another pipeline's struct throws. The library keeps no settings
  of its own and opens no window but its views'; the test apps show sliders (`tests/common/pipelineGui.h`).
- `Renderer3D` resolves each submission's parameters and keeps the frame's distinct ones in a `PipelineParameterList`,
  which looks only at its latest entries for an equal one, so equal values far apart start a new run. An
  application that rotates through more distinct values than that look-back (across all pipelines) gets a draw per
  object; submitting equal values together avoids it.
- The scene pass's runs group by the entry's index, and the constants are pushed when it changes, in the scene pass and
  in the velocity prepass for the variants that declare them. The shadow, picking and outline lists ignore it.
- The blocks are the parameter structs themselves except for crosses and the cube map, whose blocks start with a
  position (`makePushConstant`, `Renderer3DPushConstants.h`); the cube map's is the camera position of the view being
  drawn.

## Sky

The raster scene pass begins with a fullscreen sky pass (`PipelineType::sky`, no depth test or write) that rebuilds
each pixel's view direction as the ray generation shader does. It shares `common/Sky.glsl` with the miss shader, so
both paths show the same background, and a ray traced frame with nothing to trace shows it too.

- **Settings.** Each view has a `SkySettings` (`Sky.h`; `ViewConfig::sky`, `View::setSkySettings`): a gradient of
  zenith, horizon and ground colors with a falloff, a disc with a glow (a sun or a moon), and stars. The defaults are a
  clear day with neither. They are data, not a hook for the application's own shader.
- **One block for both paths.** `Renderer3D::recordViewUniforms` writes the view's `SkyUniform` by command, whether the
  view is traced or not, and the same buffer is binding 3 of the scene set and binding 7 of the ray tracing set
  (`VKE_SKY_BINDING`), so a view's reflections, its glass and the ray behind its cloud see its own sky. The buffer is
  one 96 byte update per view; changing the settings every frame costs nothing more.
- **The model** is `common/SkyModel.glsl`, which the `skyModel` check compiles as C++. A disc or stars that are off are
  skipped by a branch on the uniform. The stars are procedural and fixed in world space: a grid on the faces of a cube
  around the eye, at most one star in a cell and wholly inside it, so a pixel looks at one cell.
- **It lights nothing.** Surfaces have no sky ambient and the disc is only drawn; the application sets a
  `DirectionalLight` to match. The fog's ambient follows the gradient ([Volumetric fog](#volumetric-fog)).

## Ray tracing

- With ray tracing on, the ray generation shader also writes the primary hit's depth (the value raster would write,
  `RenderInfo::getJitteredProjectionMatrix()`, whose depth is the unjittered projection's; a translucent cloud reports
  what is behind it), and a composite pass
  (`PipelineType::rayTracingComposite`) writes the traced color and depth into the same scene pass.
- A cloud is a box in the acceleration structure (AABB geometry, the only one). `cloud.rint` only finds it;
  `cloud.rchit` first traces the same ray with AABBs skipped (`rayTraversalPrimitiveCulling`), then marches from the
  entry to the nearer of the exit and the surface found, and blends over what that ray saw (over the sky at the
  recursion limit). The opacity follows the average density over the ray's whole way through the box, of which a surface
  inside, or a camera inside, leaves a part. What lies past the far plane is still drawn, averaged by itself. The march
  is `rayTracing/CloudMarch.glsl`, which the `cloudMarch` check compiles. A ray that starts inside the box spends a
  recursion level on the cloud before it reaches a surface, so mirrors inside a cloud show fewer bounces.
- The cloud casts its shadow by being marched, not traced: its instance has no light class bit, so no shadow ray
  meets its box, and the hit shaders scale each light no solid blocks by `cloudTransmittance`
  ([lighting-and-shadows.md](lighting-and-shadows.md#cloud-shadows)). Its uniform (`CloudUniform`, with the box's
  translation, scale and an enabled flag) is written every frame, with or without a cloud. Raster views draw no cloud,
  so they show no cloud shadow either.
- Shadow rays would walk every overlapping instance, so the shadow casters that hold still share one world space BLAS,
  whose one instance has every light class's bit, so only casters that shadow every light join it; their own instances
  give those bits up and keep their view bits, so
  camera and secondary rays see them as before. It has one geometry per caster, read from the model's own vertex and
  index buffers and placed by a per-geometry transform, so a rebuild copies no vertices on the CPU. It costs memory
  instead, since merged triangles are no longer shared between instances; `StaticShadowSet::s_maxMergedTriangles`
  bounds it, and casters past that keep their own instances, as do those with a zero scale or a matrix that is not
  finite. `StaticShadowSet` (headless test `staticShadowSet`) decides the members. An object joins once it has held the
  same model and matrix for 60 traced frames, and rebuilds that only add are at least that far apart. A member that
  moves, changes model or is not submitted forces a rebuild in the same frame, before the TLAS, so no shadow is stale,
  and does not join again while it lives. If the last rebuild was fewer than 60 frames before, the BLAS is released
  instead, every caster gets its shadow bit back that frame, and the still ones merge again after that gap. An
  application should submit off-screen casters every frame, since a member that is missed once never merges again.
  Volume surfaces, foliage, the cloud, the parts of rigged objects (`Caster::staysApart`, as they move with their pose)
  and [cut-out](#alpha-cutout) objects are not merged; one that becomes cut out
  leaves as a moved one does, but may join again once it is not. When a caster's model gains or loses levels in device
  memory, others usually follow, so the BLAS is released and nothing merged until 600 frames passed without one
  (`s_streamedSettleFrames`).
  `EngineConfig::Rendering::mergeStaticShadowCasters` (`RenderingManager::setStaticShadowCasterMerging`) turns it off.
  When there is no memory for the BLAS and its scratch, which a rebuild may first wait for the GPU to get back, the
  casters keep their own instances, whose shadows are the same. They merge again (after settling for 60 frames) once 240
  traced frames have passed and the memory budget has room for a quarter more than the build needed
  (`MemoryRetry`, headless test `memoryBudget`). Each further failure doubles that wait, up to 15360 frames, and those
  attempts do not wait for the GPU, so a still scene whose BLAS never fits does not hitch. The bytes are the failed
  build's, so a scene that shrinks a lot can wait longer than it needs to; setting the merging again starts over.
- Foliage is traced, not drawn over the trace: its generated triangles are one more TLAS instance, not opaque, as a
  [cut-out](#alpha-cutout) object's is, so camera and secondary rays are not forced opaque ([foliage.md](foliage.md)).
- View-only geometry (`isViewOnlyPipeline`: `texturedPlane`, rasterized rather than traced, and casting no shadow),
  smoke systems (alpha blended, not in the acceleration structure), particle systems, lines, grid, outlines, on-top
  lines and 2D then draw as in raster, and the view-only objects, smoke, particles, tested and x-ray lines and the grid
  are tested against the traced depth.
- Particle systems (`ParticleSystem`) are drawn after smoke, in the scene pass and over a trace alike: quads that face
  the camera, stretch along the particle's screen-space velocity or lie flat in the world XZ plane (the description's
  `facing`), and sample its texture at the particle's flipbook frame (at its frame rate, or over its life) times its
  color, inside the frame's cell (clamped half a texel of the level read in, the LOD capped so a cell keeps two texels;
  neighbors stay out wherever cell edges fall on that level's texel edges), or draw a soft round sprite without one.
  It is an indirect draw whose instance count is the step's live
  particles, each instance reading its particle through the step's alive list from the simulation's buffer, depth tested
  and not written, alpha blended or additive per system. A view draws its alpha systems farthest first (by the distance
  from the view to the center of the system's bounds, or its emitter's position), then the additive ones in submission
  order (`particleSystemDrawOrder`). Each alpha system's particles are sorted farthest first for each view on the GPU
  (`ParticlePipeline::recordSort`, from `Renderer3D::recordViewUniforms`, a bitonic sort planned by
  `particleSortPasses`, keys from the view-space depth of the particle's center, equal keys ordered by slot so particles
  at one depth keep their order from frame to frame): the vertex shader reads the view's sorted list
  (`PARTICLE_FLAG_SORTED`) instead of the alive list.
  `RenderingManager::setParticleSorting(false)` (`EngineConfig::Rendering::sortParticles`) records no sort and draws
  every system through the alive list, in no particular depth order; each system's sort buffers shrink to 8 bytes when
  it is next submitted, so one that is no longer submitted keeps them until then. A frame takes the setting as its
  compute work is recorded, so a change made by an overlay callback applies from the next frame. The sort is recorded between views' passes, so one
  list per system and frame slot serves every view, with barriers before it (the earlier view's draw reads) and after it
  (the draw's vertex shader reads). Additive systems are not sorted. The offscreen pass waits for compute at the
  indirect, vertex input, vertex shader and compute shader stages (the sort reads the step's particles and counters).
  Their camera is written per view with the other per-view uniforms. A view skips a system whose world bounds
  (`getWorldBounds`) miss its frustum (a system without bounds is drawn everywhere). `viewOnlyDrawsTestDepth` counts
  them, culled or not.
- Depth written by a shader differs at every pixel, so the hardware can't compress it and stores every MSAA sample in
  full. On frames where nothing drawn afterwards tests depth (no view-only objects, smoke or particles, no tested or
  x-ray lines, grid off; `Renderer3D::viewOnlyDrawsTestDepth`), `PipelineType::rayTracingCompositeColor` writes the
  color alone.
- Ray recursion is bounded by one limit, `rayRecursionDepth` (`physicalDevice/RayRecursion.h`, also
  `rayTracing/RayRecursion.glsl`, which the `rayRecursion` check compares). The pipeline requests it as
  `maxPipelineRayRecursionDepth`, a shader runs at the level its `payload.depth` names (primary hits are 1), and every
  `traceRayEXT` or shadow ray query (`rayQueryInitializeEXT`) outside the ray generation shader is guarded by
  `canTraceFrom(depth)`, so no ray runs a shader past the limit. A hit at the limit traces nothing: it adds no
  reflection or continuation, no solid shadows its lights (the cloud, marched rather than traced, still does), and
  glass takes the sky color of the bent ray. A device whose `maxRayRecursionDepth` is lower does not ray trace
  (`checkRayTracingSupport`).
- Glass (an object with `refractivity` above 0) bends a ray at both surfaces (`rayTracing/Refraction.glsl`, which the
  `refraction` check compiles). A ray entering it is lit and blended with what the bent ray finds by `refractivity`,
  and that ray is the one kind that does not cull back faces, so a back face hit of a one-sided object means a ray
  inside glass ([two-sided objects](#two-sided-objects) are hit from behind by any ray). There the normal is flipped,
  and a refractive object only transmits: no lights, reflection or blend. The ray that goes on out culls back faces
  again; one reflected past the critical angle stays inside and does not. An object without refractivity seen from
  behind inside glass is lit as its other side. A pane takes three recursion levels (entry, exit, what is behind) and
  two in a row take five, so what is behind both is at the limit.
- Glass must be a closed mesh with outward winding: a single-sided sheet has no exit surface, so the ray keeps the
  bent direction and goes on seeing back faces. A leaf or a cloud passes the ray on with the flags it came with, so it
  finds the exit too. There is no record of nested media: leaving any glass object puts a ray back in air, and between
  two touching panes it bends once more, as if entering from air. A ray going on inside starts `glassRayOffset` past
  the surface, so a pane thinner than that loses its exit; one going on outside starts that much before it. Where
  something touches the glass, such as the floor it stands on, a short ray query finds it (`isTouched`) and the ray
  goes straight on to it, since the two surfaces are in one plane and either could be hit first.
- Traced textures are filtered as in raster. Every color ray carries a ray cone in its payload (`coneWidth` at its
  origin, `coneSpread` per unit distance; `rayTracing/RayCone.glsl`, headless test `rayCone`). The ray generation
  shader starts it at width 0 with the spread of raster's pixel footprint, which depends on view depth, so the spread
  is scaled by the ray's depth per unit distance. A shader that traces a color ray sets `coneWidth` to the width at
  the new origin and leaves the spread, so a reflection is filtered for the whole path; a cloud traces its own ray
  again from the same origin and so leaves both. The object, volume surface and foliage hit shaders cut the cone with
  the triangle's plane and give the ellipse's two axes to `textureGrad` as gradients, so the sampler filters
  anisotropically. No hit shader calls `texture()`, which would read mip 0. Known limit: curved mirrors and glass do
  not widen or narrow the cone.
- `RayTracer` keeps its TLAS, instance, scratch and mesh-info buffers per frame in flight (mapped where the CPU writes
  them, grow-only) and records the TLAS build into the frame's command buffer, so a steady scene grows no buffer and
  never waits on the queue. It rewrites only the current frame's descriptor set
  (`DescriptorSet::updateDescriptorSet`), since the other frames' sets may still be in use. The objects are compared
  and their instances filled on the `JobPool`'s free workers and the frame thread (above 1024 of them, which allocates
  the parallel loop's state and jobs), from BLAS device addresses that `Model` and `Mesh` ask for once, when the
  structure is made.
- An object's instance, mesh info and static shadow caster are computed again only when it changed, and one that changed
  is the only one looked at. With a ray tracer, the table write notes each slot whose `SlotState` differs, and apart
  from those the slots whose texture only scrolled (`TracedInputs.h`; the notes pile up over frames that are not
  traced). `TracedInputs` turns them into traced indices (`SubmittedObjects::getTracedIndices`), updates those cutoffs,
  and walks the instance masks of the objects that are not a batch's, or all of them when the view classes answer
  otherwise (`RayViewClasses::getAnswerRevision`), the batches were rebuilt or a later submission widened a batched
  entry's views. It gives the ray tracer a version of the traced list (`TracedObjects::version`) with the indices
  changed and only scrolled since the version before, or says that any may have: another slot count, a slot that joined
  or left the scene, or an update that threw.
- While the version and `Model::getBufferReplacements` (geometry residency replaces a model's buffers without touching
  its objects) are as last seen, `TracedChanges` compares no object, and none is read once each frame in flight's
  buffers hold it. It compares the listed ones when its last finished comparison was of the version just before and they
  are at most a quarter of the list, else all of them. A scroll changes the mesh info alone: no instance or caster. The
  indices found in the last `TracedChanges::s_listedFrames` frames are kept, so a buffer written that recently is
  brought up to date from those lists; an older one, or one behind a frame that changed more than a quarter of them or
  had another count, is walked whole, as a new buffer is. Instances also follow the merged casters and the light
  classes' bits. The static shadow set is given every caster only when the list differs from the one of its last update,
  else the changed ones. Headless tests: `tracedChanges`, `staticShadowSet`.
- What the path choice and the view classes ask of the traced objects comes from `TracedSummary` (headless test
  `tracedSummary`), made once a frame before the paths are chosen, and only with ray tracing on: each distinct traced
  view mask with the feature bits of its objects (refractive, two-sided, mirrored, reflectivity outside [0, 1], alpha
  cutoff; `utilities/TraceFeatures.h`), the cutoff as the entry's pipeline applies it. The batches' part is kept
  while they are not rebuilt and no object's bits change (`TraceFeatures::getChanges`, which moving and fading leave
  alone); the other submissions are added every frame. Only when one of them widened a batched entry's views is every
  entry read again. So a still frame reads no batched object here, and a new question of this kind needs a bit.
- A hit on an object reads its triangle from the model's own vertex and index buffers, the ones raster draws, so ray
  tracing keeps no copy of the geometry. Each object's `MeshInfo` (binding 5 of the ray tracing set, in the order of the
  TLAS instances) carries the two buffers' device addresses, read through `ModelVertexRef` and `IndexRef`
  (`HitGeometry.glsl`), as a volume surface chunk's `VolumeChunkInfo` does. The shader's `Vertex` is `Vertex.h`'s: a
  `static_assert` there and the `textureScroll` check hold both to one std430 layout. A frame's instances and mesh infos
  come from the same submissions, and a released model is retired whole, so its buffers live as long as its BLAS does
  for every frame that traces it.
- The traced textures (object textures, specular maps and foliage textures) share one array in binding 11 of the ray
  tracing set. Its size is `PhysicalDevice::getRayTracingTextureCapacity()`: the smallest of the device's sampler and
  sampled image limits per stage and per set, less a reserve for the other bindings, capped at 8192
  (`rayTracingTextureCapacity`, `utilities/TextureSlots.h`). The per set limits also give up the shadow maps the
  device binds beyond the default ones, which are in the pipeline layout through the lighting set
  ([lighting-and-shadows.md](lighting-and-shadows.md#shadow-map-pool)). The set layout, the descriptor pool and the
  variable descriptor count of each frame's set all use that one value, which is fixed for the device, so a set is never
  reallocated. `TextureSlots` gives each distinct texture the next slot, in first-seen order, without allocating. The
  objects' slots are kept until some index has another texture or their number changes, foliage's are given again every
  frame, and every slot's image info is read every frame, since texture residency replaces views. Past the capacity a texture shows slot 0's texture and a warning is printed once, so no index the shaders
  read reaches the written count.

## Ray query shading

- A ray traced view is shaded by one compute shader with ray queries (`rayTracing/RayQueryShading.glsl`,
  `RayQueryShadingPipeline`) instead of the ray tracing pipeline, unless the frame has a cloud. Its shaders are far
  smaller than the hit shaders, so the GPU runs many more threads at once. It writes the same color and depth images
  (general layout, compute writes), so everything after is unchanged, and its span is also named "Trace".
- What a frame needs beyond opaque objects is a set of specialization constants (`RayQueryFeatures`: glass, foliage,
  volume surfaces, more lights than cull entries, two-sided objects, alpha cutouts, masked lights: a light left out of
  the view or with a shadow cull mask of its own, without which no hit tests a view mask). `PipelineManager` creates a
  pipeline for each combination when a frame first uses it, so the rest, the ray stack included, is compiled out.
- The first surface of a pixel comes from the view's [G-buffer](#g-buffer), recorded before the dispatch: `object`
  surfaces, through `gbufferObjectTraced`, which also writes the reflectivity into the specular image's alpha, and
  volume surfaces, which write reflectivity 0 and a color alpha of 0.75 that marks them. Unmarked pixels show the sky.
  `RayQueryPrimaryShading.comp` finds the first surface with a ray query instead, with no G-buffer: when the G-buffer
  cannot hold what the view shows (an object the view sees is drawn with a pipeline other than `object`, has a
  mirroring transform, as raster and rays cull opposite faces, or has a reflectivity outside [0, 1]; a volume surface
  has a mirroring transform, which turns its G-buffer normal around; the view has a
  refractive object; the frame has foliage) and with `VKE_RAY_QUERY_PRIMARY=1`.
- It shares the hit shaders' code: `HitShading.glsl` (lighting, shadow rays and the light hierarchy),
  `HitGeometry.glsl`, `VolumeHit.glsl`, `FoliageHit.glsl`, `foliage/FoliageShading.glsl`, `Refraction.glsl` and
  `GlassContact.glsl`.
- The hit shaders' recursion is one loop to the depth limit, their `mix()` unrolled into a sum weighted by what each
  surface lets through. Glass splits a ray: the reflection is followed first and the bent ray waits on a stack, which
  holds at most one ray for each level below the first. Foliage candidates are confirmed where `foliage.rahit` would
  keep the hit. The viewer of each surface is its ray's origin, as in the hit shaders.
- A G-buffer position is only as exact as the depth value, so its shadow rays start off the surface
  (`deferredShadowOrigin`): twice the depth rounding (d^2 / near / 2^24 at view depth d, plus d / 10^6) back along the
  view ray and four times that along the normal (at most a pixel's height there), and on a volume surface also as far
  along the normal as `volume.rchit`'s do. Those rays aim at their light from where they start. A shadow caster closer
  to a surface than the offset casts no shadow on it; the offset grows with d^2 / near.
- The G-buffer holds an object at its [level of detail](#levels-of-detail) while the rays meet the model itself, so
  a point of a coarser level can lie inside the traced surface, which would shadow it in patches and, on a two-sided
  object, whose back faces rays do not skip, reflect it in itself once the way out of it is longer than the 0.1 units
  a reflected ray skips. The shadow rays and the reflected ray of such a pixel therefore start the level's error
  further along the normal, which is about the pixel error seen from the camera. Where the rays meet a coarser level
  too, for lack of memory, both errors count (`tracedLodError`). The error travels as the color
  image's alpha, in steps of a factor of the square root of 2 rounded up (`common/LodError.glsl`, headless test
  `lodSelection`). No other ray starts from the G-buffer, as a view with glass has none. Primary ray queries and the
  ray tracing pipeline start from the model itself.
- What differs from the pipeline with the G-buffer: the first surfaces' textures are filtered by raster's derivatives
  rather than by ray cones, colors and the reflectivity are 8 bit and the normal octahedral, and single pixels on
  silhouettes can fall to the other side. With primary ray queries the image is the pipeline's but for rounding, and
  where two surfaces share a plane, such as glass standing on a floor, which one a ray hits.
- Volume surfaces also differ on either path by the [dim light skip](lighting-and-shadows.md#light-hierarchy) of
  `HitShading.glsl`: `volume.rchit` traces a shadow ray for every light, so a light too dim to be worth one can be
  shadowed there and not here.
- `chooseRayTracedPath` (`renderer3D/RayQueryShading.h`, headless test `rayQueryShading`) picks the path and features
  per view and frame. With more views told apart by their masks than the TLAS has classes, the shader also holds what
  the rays of the extra views can then hit. Each view prints its path to stderr, and again when it or its reason changes.
- `VKE_RAY_QUERY_SHADING=0` uses the ray tracing pipeline everywhere. Both variables are read once, at startup.
- A ray query shaded view with the G-buffer holds the G-buffer and velocity images (20 bytes a pixel) and records their
  passes. Raster views are not affected.
- GPU ms of an offscreen frame on an RTX 3070 Ti at 2560x1440, 233 overlapping meshes (209k triangles, 34 reflective)
  under 1 directional, 3 point and 4 spot lights: the pipeline 3.5 to 4.1 (trace 3.0 to 3.5), ray query shading 2.9 to
  3.2 (trace 2.0 to 2.2 and G-buffer 0.35), with primary ray queries 3.4 (trace 2.8). Rasterizing the first surfaces
  pays off less the more triangles there are: at 4.3 million, the G-buffer cost 1.4 and primary ray queries won.
  With glass, foliage or many lights the trace alone took 5 to 20 percent less than the pipeline's.

## Outlines

`Renderer3D::renderOutline(object, color)` outlines an object (width: `setOutlineWidth`, in pixels of the view
[as shown](#render-resolution), and only
in the views its view mask includes) on
top of however it is drawn normally, so it keeps its own material. A mask pass before the scene pass draws the
outlined objects' own draw calls, without a depth test so the outline shows through occluders, into a single-sample
`R8_UINT` mask (value = color index + 1, at most 255 colors), and a fullscreen composite then draws a disc-shaped
border around the masked pixels, inside the scene pass. The mask follows whatever geometry an object's draw call
produces, so skinned or instanced objects would be outlined without changes here.

An object submitted this frame with an alpha cutout pipeline (`usesAlphaCutout`, e.g. `texturedPlane`) or with a
[cutoff](#alpha-cutout) that applies is outlined
with `outlineMaskAlphaTested`, which samples the material's texture and discards below the cutoff, so the outline
follows the visible shape rather than the quad. `buildOutlineRuns` finds those objects by looking them up among the
frame's submissions (a reused, sorted scratch list) and builds a second run list for them, grouped by material too;
an outlined object that isn't submitted is outlined as opaque, and one submitted with both kinds is cut out.

## Debug lines and shapes

- `Renderer3D::renderLine` draws debug lines with a color, a width in pixels of the view as shown (each segment is expanded to a screen-space
  quad in the vertex shader, so `wideLines` is not needed) and an optional lifetime.
- `renderBox/Sphere/Capsule/Cylinder/Cone/Arrow/Frustum/Axes` build wireframe shapes (`DebugShapes`) out of those
  same lines, so they share the batch, its limit and its lifetimes.
- `DebugStyle::depth` (or `renderLine`'s `depth`) picks `DebugDepth::tested` (hidden by geometry), `onTop` (no depth
  test, drawn last in the scene pass after the outline composite) or `xray` (tested where visible, 35% alpha where
  hidden). The modes share one instance buffer with a 10,000-line slot each.

## Projection

Each view's field of view and clip planes are set with `View::setProjectionParameters` and travel in
`RenderInfo`, whose `getProjectionMatrix()` is the camera projection for culling, mouse picking and the velocity
matrices and whose `getJitteredProjectionMatrix()` is what rasterizing and tracing into the scene color use (the same
matrix unless the view has temporal anti-aliasing, [Temporal anti-aliasing](#temporal-anti-aliasing)). Ray tracing
takes its field of view and clip planes, cutting camera rays at the planes' view-space depth (lights have their own
projections).

## Present mode and frame rate cap

The present mode is a `PresentMode` preference (`EngineConfig::Rendering::presentMode`,
`RenderingManager::setPresentMode` at runtime) resolved against the surface by the pure `choosePresentMode`; the
frame rate cap (`EngineConfig::Rendering::frameRateLimit`, `RenderingManager::setFrameRateLimit`) is enforced by
`FrameLimiter` at the start of `VulkanEngine::render()`. [frame-pacing.md](frame-pacing.md) is the home of both.

## Frame synchronization

- `FrameScheduler` (owned by `RenderingManager`, also used by `ComputingManager` and the engine loop) owns all frame
  synchronization: one timeline semaphore paces the CPU and orders the per-frame compute -> offscreen -> swapchain
  submissions; binary semaphores are used only for WSI acquire/present.
- A frame owns three timeline values (`FrameTimeline.h`, headless test `frameTimeline`) and always reaches the last.
  Compute is submitted only when something dispatches (dots, or smoke or particle systems this frame); a frame without
  it skips both the submission and the first value, and the later submissions of that frame wait for no compute value.
  The decision is made at the start of `render()`, from the dots and the systems submitted before it, so a system
  submitted later in the frame is not dispatched that frame. The particle systems' parameters
  (`ParticleSystem::prepareSimulation`), the smoke systems' and the dots' per-frame uniforms are written before the
  compute is recorded, since compute is submitted before the frame's other updates run.
- An exception during `render()` abandons the frame: `VulkanEngine::render` ends it (`FrameScheduler::abandonFrame`, a
  frame end behind whatever the frame submitted), drops what was submitted for it, begins the next ImGui frame and
  throws on, so the application can catch it and keep rendering. A swapchain image the frame had acquired cannot be given
  back without showing it, and its semaphore stays signaled, so the next frame that needs an image takes over both
  (`ImageAcquisition.h`, same test) instead of acquiring. Rebuilding the swapchain lets go of it
  (`releaseHeldImage`). When the frame had made its last submission already, presenting may be what failed, so the next
  frame rebuilds the swapchain.
- What an abandoned frame recorded before its offscreen submission never ran, so state that says it did is settled only
  after that submission (`Renderer3D::submitted`, `View::m_submissions`, `FrameRequests`). Otherwise the next frame
  restarts the view's histories and exposure, renders a requested frame again, builds the static shadow BLAS again and
  takes the one-shot picks.
- A resize reaches the engine while events are polled, at the start of `render()`. The swapchain is rebuilt then, before
  an image is acquired, because an image of the old size can no longer be presented: during a drag every frame would be
  lost. ImGui laid the frame out for the old size, so `ImGuiInstance::render` fits its draw data to the new image and the
  layout follows one frame later.
- While the main window is minimized, frames skip the swapchain pass and end with
  `submitFrameEndWithoutSwapchain`: detached windows (possibly a view) keep rendering, and with none on
  screen the loop waits for window events instead.
- `Profiler` reads a frame's GPU timestamps when `FrameScheduler::beginFrame` has waited on its slot, so it relies on
  a slot being reused only after its previous frame finished ([profiling.md](profiling.md)).
- Barriers use Synchronization2 (`vk::ImageMemoryBarrier2` via `CommandBuffer::pipelineBarrier`).
