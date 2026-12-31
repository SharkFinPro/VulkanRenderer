# AGENTS.md - Pipelines

Agents load this file when they read a file in `source/components/pipelines/`. It holds what a change here must
keep, and is the home of the pipeline conventions. Draw-side use of pipelines is in
[docs/architecture/rendering.md](../../../docs/architecture/rendering.md).

- `PipelineManager` builds and owns pipelines keyed by the `PipelineType` enum
  (`implementations/common/PipelineTypes.h`), the central key tying render requests to pipelines, and exposes
  bind/push-constant/descriptor helpers. Most graphics pipelines are option structs built in
  `pipelineManager/PipelineConfig*.h` and registered in `PipelineManager::createPipelines`; pipelines with their own
  class live in `implementations/`, and vertex input definitions in `implementations/vertexInputs/`.
- Every shader that samples an object's texture takes its coordinates through `transformTextureCoord`
  (`shaders/common/TextureTransform.glsl`), so every pass agrees
  ([texture transform](../../../docs/architecture/rendering.md#texture-transform)). `StandardObject.vert` gives them at
  location 4, beside the model's own at location 1.
- A new `PipelineType` is added to the `VKE_PIPELINE_TYPES` list, which declares the enumerators and their debug
  names (`pipelineTypeName`) in one place. One drawn through `renderObject` is also added to `isObjectPipeline`'s
  list (`objectPipelineTypes`), or it is refused.
- The object pipelines share one set numbering: set 0 is the scene set, set 1 the material set (texture and specular
  map), then the pipeline-specific sets (lighting or cube map at 2, noise at 3). The shadow, picking and
  outline-mask pipelines carry only what they read. A new object pipeline follows the same numbering.
- An object pipeline's settings are a struct in the `PipelineParameters` variant
  (`renderingManager/renderer3D/PipelineParameters.h`): a new one needs its case in `defaultPipelineParameters`, its
  block in `Renderer3DPushConstants.h` matching the shader's and the range here, its stages in `pushConstantStages`
  (`PushConstantStages.h`) and a layout check in `tests/pipelineParameters`.
- Specialization constant 16 is taken: every stage of every pipeline gets `lightsInLinearSpace`
  (`shaders/common/SceneColor.glsl`), merged with the pipeline's own constants by `LightingSpecialization.h`.
- A pipeline that draws objects and culls back faces, or lights them, is listed in `hasTwoSidedVariant`
  (`PipelineTypes.h`): `PipelineManager` builds it a second time without culling, with specialization constant 0
  (`shaders/common/TwoSided.glsl`) set on every stage, and every loop that binds it rebinds per run
  ([two-sided objects](../../../docs/architecture/rendering.md#two-sided-objects)).
- A pipeline that draws `object` geometry is listed in `hasAlphaCutoutVariant` (`PipelineTypes.h`): it is built again
  with specialization constant 1 (`shaders/common/AlphaCutoff.glsl`) set, one-sided and two-sided, with the material
  set in its layout ([alpha cutout](../../../docs/architecture/rendering.md#alpha-cutout)).
- The velocity prepass pipelines (`velocityObject`, `velocityObjectCullBack`, `velocityTexturedPlane`,
  `velocityCurtain`, `velocityVolumeSurface`; `velocityPipelineFor` maps a main pipeline to its variant) take the scene
  set at 0, the material set at 1 (only what discards by alpha reads it) and the velocity set at 2 (previous models
  and the two view-projections), and a variant culls as the pipelines it stands for do. Only `velocityCurtain` has a
  push range; the others get none of the main pipeline's constants. Each foliage kind's velocity pipeline is built by
  its `FoliagePipeline` (set 0 as its raster pipeline's, set 2 the velocity set) and is not a `PipelineType`.
- The G-buffer pipelines (`gbufferObject`, `gbufferVolumeSurface`; `gbufferPipelineFor` says which main pipelines the
  G-buffer pass takes) use the velocity pipelines' sets, the volume surface's with its palette at set 1, and add color
  formats through `additionalColorFormats`, in the order of the shader's outputs. `gbufferObjectTraced` takes the place
  of `gbufferObject` in a ray query shaded view, to write the reflectivity too.
- A pipeline drawn in the views' scene pass is made with `createScenePipeline`, or, in a class of its own, again by
  that class's `recreateScenePipelines`, which `PipelineManager::recreateScenePipelines` calls; it takes its sample
  state from `getMultsampleState`. Any other pipeline is `multisampleStateNone`
  ([rendering.md](../../../docs/architecture/rendering.md#multisampling)).
- `deferredLighting` is a fullscreen pass in the scene pass: the G-buffer at set 0, the lighting set at 1,
  and `DeferredLightingPush` (`renderingManager/Deferred.h`).
- `temporalResolve` (`createTemporalResolvePipelineOptions`) is a fullscreen post pass into `sceneColorFormat` with its
  own set use: the chain's image at set 0, the history image at set 1 (both the offscreen image layout), the view's
  velocity and depth at set 2 (`getVelocityImagesDescriptorSetLayout`) and the view's exposure set at 3, and its push
  block is `TemporalResolvePush`.
- The lit pipelines share the set 2 declarations and shadow lookups in `shaders/common/SceneLighting.glsl`, and the
  loop over point and spot lights in `shaders/common/LightWalk.glsl`.
- `volumeSurface` is drawn by `renderVolumeSurface` (`renderObject` rejects the volume pipelines); its set 1 is the
  surface's palette, `AssetManager::getVolumeMaterialDescriptorSetLayout`
  ([volume-surfaces.md](../../../docs/architecture/volume-surfaces.md)).
- `texturedPlane` is unlit and cut out: it discards texels below alpha 0.5 (`common/AlphaCutoff.glsl`), and picking
  and the outline mask draw it, and cut-out objects, with `mousePickingAlphaTested` and `outlineMaskAlphaTested` so
  transparent texels aren't pickable or outlined; it casts no shadow, being view-only.
- A pipeline that blends over the opaque scene (smoke, particles, tested and x-ray lines, the grid: `gridFog`) has a
  second fragment shader for a view with fog, taking the fog set and the fog at its fragment's depth
  ([volumetric fog](../../../docs/architecture/rendering.md#volumetric-fog)).
- A pipeline that alpha blends into the scene or a view uses `gps::colorBlendStateTransparent`; any other blending
  state there leaves the destination's alpha alone (headless test `blendStates`: a state it does not list fails it).
- A pipeline that should be rasterized even with ray tracing on is view-only (`isViewOnlyPipeline`): it casts no
  shadow and is not traced. Scene-pass culling is opt-in (`cullsByBounds` in `Renderer3D.cpp`): list a new pipeline
  there only if the model's bounds enclose everything it draws, never one that displaces or emits geometry.
- Foliage kinds derive from `FoliagePipeline` (`implementations/foliage/`), which owns the shared raster pipeline
  pieces, the leaf texture and the kind's `FoliageGeneratorPipeline`; ray tracing hit group 3 is the foliage hit
  group (closest and any hit). [foliage.md](../../../docs/architecture/foliage.md) lists the steps for a new kind.
- Compute dispatches round the group count up (`dispatchGroupCount`, `ComputeDispatch.h`) and their shaders
  bounds-check the invocation index against the buffer length, so no particle is left unsimulated.
- Shader paths are `assets/shaders/<path under source/shaders>.spv` (e.g. `renderObject/TexturedPlane.vert.spv`),
  relative to `bin/`.
