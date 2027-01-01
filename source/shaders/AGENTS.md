# AGENTS.md - Shaders

What a change here must keep; build rules are in [build.md](../../docs/architecture/build.md).

- Shaders are globbed and compiled to `bin/assets/shaders/<path under source/shaders>.spv`. A new one needs a CMake
  reconfigure (else: "failed to open file!").
- Object shaders number sets as `source/components/pipelines/AGENTS.md` says. Vertex shaders read the object through
  `objectSlot()` (`common/SceneData.glsl`); a later stage that needs it takes the slot as a `flat` varying.
- `common/` files are shared, and several are mirrored in C++ with headless tests. Change both sides together:
  - `SceneData.glsl` <-> `renderingManager/renderer3D/ObjectTable.h`, `ObjectFlags.h`
  - `2D/Instance2D.glsl` <-> `pipelines/implementations/vertexInputs/Instance2D.h`
  - `Lighting.glsl` light and shadow structs <-> `lighting/lights/LightUniforms.h` (`lightLayout`);
    `lightAttenuation` and `softLightAttenuation` <-> `LightRange.h` (`lightRange`);
    `shadowLookupPosition` <-> `ShadowBias.h` (`shadowBias`).
    `foliage/FoliageShading.glsl`, `Smoke.vert` and `rayTracing/HitLights.glsl` repeat `SceneLighting.glsl`'s camera
    block
  - `LightShading.glsl` is GLSL that also compiles as C++ (`lightShading`): `vec3` and `float` functions
    only, with no swizzles, `inout`, `layout` or resources. Phong surface shading applies a light's color and attenuation
    only in its `combineLight`
  - `LightUnits.glsl` <-> `LightUnits.h` (`lightUnits`)
  - `SrgbTransfer.glsl` <-> `utilities/LightingSpace.h` (`lightingSpace`); colors written go through `SceneColor.glsl`
  - `SceneLighting.glsl` filter disc and constants <-> `ShadowFilter.h` (`shadowFilter` reads this file)
  - `VolumeMaterial.glsl` <-> `assets/volume/VolumeMaterial.h` (`volumeMaterials` reads this file)
  - `particles/ParticleParams.glsl` <-> `assets/particleSystems/ParticleParams.h` (`particleParams` reads this file);
    `particles/Particle.comp` step, noise and catch-up <-> `ParticleMotion.h`, its box test <-> `ParticleExclusion.h`
    (`particleParams`, `particleSimulation`); `particles/ParticleSort.comp` compare-exchange and
    passes <-> `ParticleSort.h` (`particleSort`, `particleSimulation`)
  - `post/Exposure.glsl` and `post/Tonemap.glsl` <-> `renderingManager/Exposure.h` (`exposure` reads both files);
    `post/Tonemap.frag` and `post/ExposureAverage.comp` push blocks <-> `TonemapPush`, `ExposureAveragePush` there.
    `post/Dither.glsl` is compiled as C++ (`blueNoise`)
  - `post/Fog.glsl`, `post/FogSample.glsl`, `post/FogIntegrate.comp`'s step and the fog uniform block <->
    `renderingManager/Fog.h` (`fog`)
  - `common/SkyModel.glsl` is compiled as C++ (`skyModel`); its `SkyParams` and `skyGradient` <-> `SkyUniform` and
    `skyGradient` (`renderingManager/Sky.h`). An includer of `common/Sky.glsl` outside the ray tracing set defines
    `VKE_SKY_BINDING`
  - `post/Bloom.glsl` and the `post/Bloom*.frag`, `post/TonemapBloom.frag` push blocks <-> `renderingManager/Bloom.h`
    (`bloom` reads them)
  - `post/Temporal.glsl` and the `post/TemporalResolve.frag` push block <-> `renderingManager/Temporal.h`
    (`temporal` reads them; the jitter sequence and the projection offset are C++ only, in `jitterProjection`)
  - `common/LightTiles.glsl` and `lighting/LightTiles.comp` <-> `lighting/lights/LightTiles.h`, and the
    `post/LightTileDebug.frag` push block <-> `LightTileDebugPush` there (`lightTiles` compiles the include as C++)
  - `common/LightHierarchy.glsl` <-> `lighting/lights/LightHierarchy.h` (`lightHierarchy` compiles the include as C++)
  - Compiled as C++: `SmokeMotion.glsl` (`smokeMotion`), `common/CurtainWave.glsl` (`curtainNormals`) and
    `common/LodError.glsl` (`lodSelection`)
  - `common/GBufferNormal.glsl` is compiled as C++ (`gbuffer`); `post/GBufferDebug.frag`'s push block <->
    `GBufferDebugPush` (`renderingManager/GBuffer.h`), and its channel constants follow `PostDebugView`
  - `common/DeferredPosition.glsl` is compiled as C++ (`deferred`); `lighting/DeferredLighting.frag`'s push block
    <-> `DeferredLightingPush` (`renderingManager/Deferred.h`)
  - `common/Velocity.glsl` <-> `renderingManager/Velocity.h` (`velocity` reads the shader); `post/VelocityDebug.frag`
    and `foliage/VelocitySwordfern.vert` push blocks <-> `VelocityDebugPush` there and
    `swordfern::VelocityPushConstant`; `common/CurtainDisplacement.glsl` is shared by `Curtain.vert` and
    `VelocityCurtain.vert`
  - `rayTracing/CloudMarch.glsl` and `CloudShadow.glsl` are compiled as C++ by `cloudMarch`, which also reads the cloud
    and hit shaders; `CloudDensity.glsl`'s uniform block <-> `CloudUniform` (`assets/objects/Cloud.h`, offset
    `static_assert`s)
  - `skinning/Skinning.glsl` is compiled as C++ and held to `skinVertex` (`riggedModelImport`); `Skin.comp`'s push
    block <-> `SkinningPush` (`SkinningPipeline.h`)
  - `foliage/` shape constants, strip corners, `FoliageVertex` and push-constant blocks <-> `renderer3D/foliage/` and
    the kind's pipeline (`foliageLayout` reads these files)
  - `common/TextureTransform.glsl` is compiled as C++ (`textureScroll`, which checks `ObjectData`,
    `MeshInfo` and the traced `Vertex` too)
- `rayTracing/Refraction.glsl` holds how glass bends a ray, in the subset GLSL and GLM share: the `refraction` check
  compiles it as C++ and reads `object.rchit` and `RayQueryShading.glsl`.
- `RayQueryShading.glsl` shares the hit shaders' includes: change traced shading there, with no `gl_*` ray tracing
  built-ins, and match in it what hit shaders do elsewhere
  ([ray query shading](../../docs/architecture/rendering.md#ray-query-shading)).
- The light loops of `objects.frag`, `VolumeSurface.frag` and the deferred lighting pass are
  `common/SurfaceLighting.glsl`, and the fog's is `post/FogInject.glsl` (shadows by maps or rays); keep them
  there, so views light alike.
- `common/Sky.glsl` is shared by the raster sky pass and the ray tracing miss shader, and `common/VolumeMaterial.glsl`
  by `VolumeSurface.frag` and `volume.rchit`, so raster and ray tracing look alike (and `ObjectMaterial.glsl` and
  `VolumeSurfaceMaterial.glsl` by the forward and G-buffer shaders). Keep them shared, as
  [foliage](../../docs/architecture/foliage.md) is.
- A TLAS instance mask holds view class bits from 0 up and light class bits from 7 down
  ([rendering.md](../../docs/architecture/rendering.md#view-masks), `RayViewClasses.h`). A view's primary rays use the
  camera block's `cullMask`, a shadow ray its light's `shadowCullMaskOf`, and every other ray `payload.cullMask`
  (`rayTracing/RayPayload.glsl`, the one declaration of the payload). Read `shadowMapIndex` through `shadowMapOf`.
- Rays are not forced opaque (`gl_RayFlagsOpaqueEXT`): any hit runs for foliage and cut-out objects, and every
  other TLAS instance is `eForceOpaque`. A `traceRayEXT` that can run one passes a `RayPayload`.
- **Ray recursion.** `rayTracing/RayRecursion.glsl` holds the one limit the pipeline requests (`RayRecursion.h`),
  and every `traceRayEXT` and shadow `rayQueryInitializeEXT` outside the ray generation shader sits behind
  `canTraceFrom(depth)`. A new trace call needs the guard; the `rayRecursion` check scans for it.
- A hit shader samples with `textureGrad`, its gradients from `rayTracing/RayCone.glsl`: `texture()` there reads mip
  0. A shader that traces a color ray first sets `payload.coneWidth` to the width at the new origin, from the value
  read before any trace, since the nested hits write the payload; one that starts at its own ray's origin, as
  `cloud.rchit` does, keeps the width. The `rayCone` check compiles `RayCone.glsl` (GLSL and GLM subset) and scans for
  both.
- A closest hit shader takes its point and spot lights through `rayTracing/HitLights.glsl`, which holds for any number
  of lights: no hit shader may rely on a fixed one. `object.rchit`'s light loops (`HitShading.glsl`) use subgroup operations to shade in step,
  and must stay right for whichever invocations of a subgroup reach them. An any hit shader must not include it.
- Raster and ray traced lighting must agree; see
  [lighting-and-shadows.md](../../docs/architecture/lighting-and-shadows.md).
- Push-constant blocks match their C++ payload in `Renderer3DPushConstants.h`.
