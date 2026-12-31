# AGENTS.md - Lighting

Agents load this file when they read a file in `source/components/lighting/`. It holds what a change here must
keep. The full notes are in
[docs/architecture/lighting-and-shadows.md](../../../docs/architecture/lighting-and-shadows.md).

- Shader math has C++ mirrors with headless tests. Change both sides in the same change and keep the test passing:
  `LightRange.h` mirrors `lightAttenuation` and `softLightAttenuation` (`shaders/common/Lighting.glsl`, test `lightRange`),
  `LightCull.h` gives the squared range the hit shader compares with (test `lightCull`),
  `ShadowBias.h` mirrors `shadowLookupPosition` (test `shadowBias`), `ShadowFilter.h` mirrors the filter offsets and
  `receiverPlaneTapOffset` (test `shadowFilter`, which also reads the disc and constants out of
  `shaders/common/SceneLighting.glsl`), and `DirectionalShadow.h` is the cascade fit (test `directionalShadow`).
  Keep these headers free of Vulkan and engine includes so the tests compile them alone.
- What color, ambient, diffuse and specular mean is defined once, in `lights/LightUnits.h` and
  `shaders/common/LightUnits.glsl` (test `lightUnits`, which also checks the sample values in the design note). A shading
  path or a new model reads lights that way ([Light units](../../../docs/architecture/lighting-and-shadows.md#light-units)).
- What the light setters and constructors accept is checked by `lights/LightValues.h` (test `lightValues`): a light
  never holds a non-finite value, its direction is unit length and a spot cone stays inside the two limits.
- The structs of `lights/LightUniforms.h` mirror the GLSL ones in `shaders/common/Lighting.glsl`; change both sides
  (test `lightLayout`, so keep the header free of Vulkan). A light's entry stays 64 bytes: what only a shadow lookup
  reads goes in the shadow array, indexed by `shadowMapIndex`, which exists only for lights with a map.
- `LightMetadataUniform` (`lights/LightUniforms.h`) is binding 0 of the light set: the counts, the light hierarchy's
  address and counts, then 64 point and 64 spot cull entries (std140; test `lightLayout`). The closest hit shaders
  declare it whole (`shaders/rayTracing/HitLights.glsl`), others only the counts. Written every frame.
- The light hierarchy (`lights/LightHierarchy.h`, mirrored by `shaders/common/LightHierarchy.glsl`; test
  `lightHierarchy`) is built by `prepareLightHierarchy` in ray traced frames that light more of a type than there are
  cull entries (`s_lightCulls`, which `HitLights.glsl` repeats), and never misses a light that reaches a point.
  `update` leaves the metadata naming no buffer; only the call that filled one names it
  ([Light hierarchy](../../../docs/architecture/lighting-and-shadows.md#light-hierarchy)).
- The light entry buffers grow with the lights submitted (`MappedStorageBuffer`); only the current frame's buffer and
  descriptor set change, in `update`, before anything binds the set. Per-light scratch is reused between frames
  (test `lightBuffers`: choosing the maps allocates nothing once warm). A buffer bound whole is checked against
  `maxStorageBufferRange` (`requireStorageRange`).
- The light tiles (`lights/LightTiles.h`, mirrored by `shaders/common/LightTiles.glsl`; test `lightTiles`) must never
  miss a light that reaches a point in view. A lit surface shader and the fog loop over their point and spot lights with
  `shaders/common/LightWalk.glsl`, which reads the tiles at binding 11 and needs the pixel and the world space point it
  shows (else define `VKE_LIGHTS_UNTILED`); tiles are built for a view with fog, one that draws such a surface
  (`Renderer3D::drawsWithLightTiles`: a new lit pipeline goes there) or one that shows their debug view
  ([Light tiles](../../../docs/architecture/lighting-and-shadows.md#light-tiles)).
- Raster and ray tracing must light alike: range attenuation, `facesLight` and the shadowed-when-facing-away rule
  apply in both (the one exception, a negligible light's shadow ray skipped in the hit shader, is in the design note).
  The traced path has no shadow range, so they agree only within it.
- A light lights the views its view mask includes: its entry carries the mask, the light tiles are filtered by it on
  the CPU, and every other shader loop over lights tests it (`lightsView`); a new loop must too.
- Every submitted light is kept, in submission order (entries, cull entries, tiles, hierarchy): nothing may assume a
  most lights. Only the shadow maps are limited (`ShadowMapLimits`, up to `maxShadowMapLimits`), which sizes per-map
  arrays. `lights/LightSelection.h` (test `lightSelection`) is the one rule that chooses among more casters, applied
  once in `update`, which needs the rendered views' cameras and frustums. Maps go by `ShadowImpact.h` (test
  `shadowImpact`): a shadow lookup outside every view's frustum would break it. `ShadowFade.h` (test `shadowFade`)
  then moves them between lights over time, telling lights apart by `Light::getId`.
- A map's strength goes in its shadow entry's `strength`; a change to the choice must keep strengths continuous as the
  camera moves or turns. A light with no map has a `shadowMapIndex` below 0, which the lookups treat as lit; -2 also
  stops traced shadows (`setCastsShadows`), so every new shadow test in a hit shader must check for it.
- Lights own no shadow map: `ShadowMapPool` lends one per frame, still holding another light's depth. Lend only in a
  frame that draws the maps (`drawsShadowMaps`), and clear every lent map before it is sampled. Making and freeing maps
  must never submit or wait. A map there is no memory for stops the pool until the limits are set again.
- Map sizes and layers come from `ShadowQuality` (`lights/ShadowQuality.h`, test `shadowQuality`), never a constant;
  `s_maxShadowCascades` is only array capacity. A new shape frees the pool's maps at once, so a light keeps no view of
  one. Settings the shaders take each pixel are cheaper to apply on the CPU where possible (the 1 sample radius).
- The lighting set and its lookups are also read by the fog's compute passes (`post/FogInject.comp`,
  `post/FogInjectTraced.comp`): a binding they read is visible to compute (the light arrays to vertex too, for
  `Smoke.vert`), and `SceneLighting.glsl` must not need a fragment-only builtin outside its `VKE_SHADOW_*` macros.
- Shadow bias is world-space in shadow-map texels, with no depth bias, one scheme for all three light types. Defaults
  live in `ShadowBias.h` and `ShadowFilter.h`, not at call sites.
- Point light shadow depth is reversed (near plane 1, shadow range 0) and sampled with its own greater-or-equal
  comparison sampler.
- The directional cascades are fitted per view (`DirectionalLight::fitCascades`, a value, from
  `Renderer3D::updateSceneData`). The directional shadow array is recorded per view with that view's fit
  (`recordDirectionalShadows`, from `Renderer3D::recordViewUniforms`) and the maps are rendered per raster view
  (`renderDirectionalShadowMaps`). The light entries, the other shadow arrays and the descriptor writes stay in
  `update`. Never write the recorded array from the host.
- Shadow maps are retired through the deferred destruction queue, not destroyed directly. A light
  and the `LightingManager` are `DeviceObject`s, shut down by the engine's destructor (see the logicalDevice rules).
