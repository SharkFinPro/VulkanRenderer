# Lighting and shadows

The root `AGENTS.md` summarizes this topic and links here. Read this file before changing the code it describes, and
update it in the same change when that behavior moves. Several rules here have a C++ mirror of shader math with a
headless test (`lightRange`, `shadowBias`, `shadowFilter`, `directionalShadow`, `lightTiles`, `lightHierarchy`,
and `lightLayout` for the buffer structs): change both sides together.

## Lights and range

- `LightingManager` owns `PointLight`/`SpotLight`/`DirectionalLight` (`Light` base) and drives shadow-map data.
- Every light submitted in a frame is lit, in submission order, whatever their number; only the
  [shadow maps](#which-lights-get-a-shadow-map) are limited.
  [What a light costs](#what-a-light-costs) depends on whether it has a range.
- Setters and create calls refuse non-finite values (`std::invalid_argument`, the light unchanged); directions must
  also be non-zero and are stored normalized, and a spot cone's half angle is 0.1 to 89.9 degrees (`LightValues.h`).
- A light has an optional range (`Light::setRange`, 0 = unbounded and unattenuated, the default) with windowed
  inverse-square attenuation, applied identically in raster and ray tracing (`lightAttenuation` in
  `common/Lighting.glsl`, mirrored by `LightRange.h`). Fragments at or beyond the range get nothing from the light,
  not even its ambient, and skip its shadow lookups or shadow rays. Smoke and foliage follow the
  range alike, but fall off by a fixed curve under a light without one (`softLightAttenuation`, mirrored there too).
- A surface facing away from a light (`facesLight` in `common/Lighting.glsl`, the shading normal against the
  direction to the light) takes the shadowed result without a shadow test, in both the raster lookups and the traced
  shadow rays, since such a light adds no diffuse or specular there anyway.
- The lit pipelines share the set 2 declarations and shadow lookups in `shaders/common/SceneLighting.glsl`, and their
  fragment shaders the loop over point and spot lights in `shaders/common/LightWalk.glsl`, each plugging in its own
  shading.
- Culling by range. A fragment of an object, volume surface, curtain, dots, snake or foliage, and a froxel of the
  [fog](#fog), walks only the lights of its [light tile](#light-tiles) and the lights without a range, then tests each
  against its own range (`lightAttenuation`, from the light's entry), so the lit result is that of testing every light.
  Crosses loop over every light. So does the smoke, once per particle in `Smoke.vert`: a
  point sprite covers tiles away from the center it is lit at, and its light is the same for all its pixels. A particle
  whose sprite cannot show is not lit.
- The closest hit shaders share `rayTracing/HitLights.glsl`. While neither type has more lights than there are cull
  entries in `LightMetadataUniform`, the uniform block at binding 0 (room for 64 point and 64 spot entries, each a
  position and squared range, `LightCull.h`, test `lightCull`), `object.rchit` culls every light by its entry, since
  traced frames take longer when it reads them from a storage buffer, and `volume.rchit` and `foliage.rchit` loop over
  every light. Past that all three take their lights from the [light hierarchy](#light-hierarchy). `object.rchit` steps
  through its lights in step across a subgroup either way (`PhysicalDevice` checks for the closest hit stage).
- The hit shader skips the shadow ray for a light that can add less than 1/512 to a channel (its attenuation times
  the brightest color times diffuse plus specular, `isShadowWorthTesting` in `rayTracing/HitShading.glsl`, which the [ray query shading](rendering.md#ray-query-shading) shares): such a
  light is lit unshadowed, an error under half of an 8-bit step per light. In the `linear`
  [lighting space](rendering.md#lighting-space) the limit is 12.92 times lower, since the encoding is that much steeper
  near black. Raster still shadows it, so the two agree
  to within that, not exactly.

## Light units

`lights/LightUnits.h` (shader side `common/LightUnits.glsl`, headless test `lightUnits`) defines what a light's
numbers mean, the same for every light type and shading path. `color` multiplies each of the three intensities once, and
`att` is the range attenuation above (1 for a directional light and a light without a range):

| Value | What a surface shows | Irradiance it stands for, on a surface facing the light |
|-------|----------------------|---------------------------------------------------------|
| diffuse D | `albedo * D * color * att * cos` | `pi * D * color * att` |
| ambient A | `albedo * A * color * att`, never shadowed | `pi * A * color * att`, from all around |
| specular S | highlight peak `S * color * att * specular map` | none: Phong only, not scaled by the albedo |

- The results are scene color values, where 1 is full scale before exposure and tone mapping. `color` is taken as the
  [lighting space](rendering.md#lighting-space) says; the intensities are factors, used as given.
- A shading model built on irradiance takes `lightIrradiance` (`LightUnits.glsl`): a Lambert BRDF, `albedo / pi`, fed it
  and multiplied by the cosine gives exactly the Phong diffuse.
- Who reads what: lit objects, curtains, dots, snake, crosses, volume surfaces (forward, deferred and traced) use all
  three. Smoke and foliage have no normal or highlight and take `A + D` as a facing surface, `A` outside a spot light's
  cone; without a range they fall off by `softLightAttenuation`, so an unranged light still thins them out with distance.
  [Fog](#fog) scatters `D` as irradiance and takes no `A` (its ambient is the sky's) and no `S`. The other object
  pipelines are unlit in raster only: a ray traced view lights every traced object as a surface, whatever its pipeline.
  Particle systems and clouds are unlit, though clouds [shadow](#cloud-shadows) what is under them.
- Exception: raster crosses are lit at their object space position (`Crosses.frag`), so for a moved or scaled one the
  distance and angle to a light are not the world space ones.
- Shadow map ranking (`lightBrightness`, `color` times `A + D + S`) and the hit shader's skipped shadow rays
  (`isShadowWorthTesting`, times `D + S`) are estimates of strength in the same units.

A range attenuates by the distance in world units, so the diffuse that works for a directional light is far too weak for
a ranged one, the more so in a scene with several units per meter. `diffuseForBrightness(brightness, distance, range)`
gives the diffuse with which a light lights a surface facing it, `distance` away, as a directional light of diffuse
`brightness` does; nearer surfaces are brighter. For a brightness of 1 (`-`: at or beyond the range):

<!-- light-units samples: the lightUnits test compares every cell with diffuseForBrightness -->
| Distance | Range 10 | Range 20 | Range 40 | Range 100 | No range |
|---:|---:|---:|---:|---:|---:|
| 1 | 2.00 | 2.00 | 2.00 | 2.00 | 1 |
| 2 | 5.02 | 5.00 | 5.00 | 5.00 | 1 |
| 5 | 29.6 | 26.2 | 26.0 | 26.0 | 1 |
| 8 | 186 | 68.5 | 65.2 | 65.0 | 1 |
| 10 | - | 115 | 102 | 101 | 1 |
| 20 | - | - | 456 | 402 | 1 |
| 30 | - | - | 1928 | 916 | 1 |

## Light and shadow buffers

The structs are in `lights/LightUniforms.h` and `common/Lighting.glsl` (std430; the headless test `lightLayout` parses
the shader's and compares every field).

- Each light type has a storage buffer of 64-byte entries, one cache line a light, holding what every shader reads:
  color, intensities, position and range or direction, a spot light's cone, and `shadowMapIndex`. Bindings 1 (point),
  2 (spot) and 6 (directional) of the lighting set.
- What only a shadow lookup reads (bias, filter radius, strength of the map's shadow, projections or cascades) is in a
  second array per type, bindings 8, 9 and 10, whose entry m belongs to shadow map m. Only lights with a map have one,
  so a lookup tests `shadowMapIndex` before reading it. The ray tracing hit shaders read none of them.
- `LightingManager::update` writes the entries, the hit shader's cull data and the point and spot shadow arrays once a frame, from
  the host. The directional shadow array holds a view's cascades and is recorded per view (below).
- The entry buffers are one per frame in flight and hold one entry per submitted light:
  they start small and grow to the next power of two (`MappedStorageBuffer`, `utilities/BufferGrowth.h`), never
  shrinking. `update` replaces only the current frame's, retiring the old one through the deferred queue, and rewrites
  that frame's descriptor set, so it runs before anything that binds the set is recorded. The shadow arrays are sized
  once, to the most maps the device allows.

## What a light costs

A frame has no limit on lights but memory and what the device binds in one storage buffer (below).

- A point or spot light with a range costs about what it reaches: the [light tiles](#light-tiles) and the
  [hierarchy](#light-hierarchy) leave a pixel or hit only the lights near it. Many ranged lights that reach the same
  place cost as much as lights without a range there.
- A light without a range, and every directional light, reaches everything and cannot be culled, so every shaded
  pixel, froxel, hit and smoke particle pays for it. On an RTX 3070 Ti, with geometry over about half of a 1600x900
  view (`manyLights`, Release), each light without a range adds about 24 us of GPU time to a forward raster frame, 22
  us to a traced one and 115 to 130 us to a traced one with shadows: 1000 of them take 24, 22 and 117 ms. A
  directional light adds about 9 us in forward raster, 7 us traced and 11 us with its shadow rays.
- Ranged lights that hardly overlap cost far less than their count: 16 and 4000 of them draw in 0.30 and 0.41 ms in
  forward raster and trace in 0.27 and 0.45 ms. With range 12 over the same 40 m square, 4000 take 6.9 and 7.9 ms.
  [Deferred shading](rendering.md#deferred-shading), the default, has its own table.
- `Smoke.vert` and `Crosses.frag` walk every light, ranged or not.
- A buffer that would pass the device's `maxStorageBufferRange` is refused with `std::runtime_error`, out of
  `VulkanEngine::render()`. The tile masks get there first: a bit per ranged light in view and 32 pixel tile, so at
  3840x2160 the 128 MiB every device binds holds about 130,000 such lights in one view (the rendered views share the
  buffer), and the light entries 2 million of a type. A desktop GPU that binds 4 GiB holds about 2 million and 33
  million, as the buffers grow in powers of two. Frame times give out long before: the tile pass tests each ranged
  light in view at every tile, 0.05 ms for 4000 at 1600x900.

## Shading one light

- `common/LightShading.glsl` holds the shading of one light from plain values: the ambient, diffuse and specular terms,
  none of which carries the light's color, and `combineLight`, which gives
  `(ambient + litFraction * (diffuse + specular)) * color * attenuation`. Every lit, shadowed, facing-away and
  outside-the-cone result of the Phong shading, raster and traced, goes through it (`ambientLight` where only
  the ambient reaches), so the color is applied exactly once. The headless check `lightShading` compiles the file as
  C++. Smoke and foliage keep their own simpler functions in `Lighting.glsl`.
- A highlight's viewer is the camera in raster and the ray's origin at a traced hit (`gl_WorldRayOriginEXT`), so a
  reflection shows the highlight as seen from the mirror.

## Shadow range and binding

- A shadow map covers only the light's shadow range (`Light::setShadowRange`, default 1000, matching the camera's
  default far plane, and clamped to the light's range by `getEffectiveShadowRange`; the far plane of its shadow
  projections), and fragments beyond it are lit, not shadowed.
- Only the lights with a map have it drawn and bound. Each light's
  entry carries its `shadowMapIndex` into the maps and the shadow array (below 0 when it has no map, which the lookups
  treat as lit). The shadow entry carries the `strength` of the map's shadow: the three lookups (`pointLightShadow` and
  the like) mix from lit toward the map's result by it, do no lookup at 0 and return the map's result unchanged at 1.
- `Light::setCastsShadows` (default true) switches a light's shadows, in raster and ray tracing alike. It only sets a
  flag, read in the next frame. Such a light's index (`shadowMapOf(shadowMapIndex)`, whose word also holds the traced
  cull mask) is -2 (`s_castsNoShadows`, `noShadowsIndex` in `Lighting.glsl`), for which the hit shaders test no shadow,
  solid or cloud; -1 is a light that casts shadows but has no
  map, which they still trace.
- Only scene entries cast shadows, in the maps and in the traced path alike: a view-only submission (an unlit icon,
  `isViewOnlyPipeline`) never does, and an object submitted with several pipelines is drawn into each map once
  ([rendering.md](rendering.md)).
- A light lights only the views its [view mask](rendering.md#view-masks) includes, and a caster shadows it only when
  their masks share a view; with the default light mask every shadow-casting submission shadows it, whichever views
  draw the submission. Traced shadow rays follow the same rule by the instance mask
  ([rendering.md](rendering.md#view-masks)).
- The ray traced path has no shadow range and no limit of shadow maps (every light that casts shadows
  and faces a surface is shadowed, at full strength), so raster and traced shadows agree only within the
  range, on the lights with a map. The same holds for [fog](#fog).

## Shadow quality

`ShadowQuality` (`lights/ShadowQuality.h`; `EngineConfig::Rendering::shadowQuality`,
`LightingManager::setShadowQuality` between frames) trades shadow detail for time and memory, for all lights. A value
out of range throws `std::invalid_argument` and changes nothing (headless test `shadowQuality`). The defaults are the
finest the engine drew before there was a setting.

| Field | Default | Takes | Effect |
|---|---|---|---|
| `pointMapSize`, `spotMapSize`, `directionalMapSize` | 1024, 1024, 2048 | powers of two, 128 to 8192, within the device's image limits | Side of each map |
| `maxCascades` | 4 | 1 to 4 | Layers of a directional map, and the most cascades a light is fitted (the light keeps its own `setCascadeCount`) |
| `filterSamples` | 16 | 1, 4, 16 | Lookups of a filtered shadow ([filtering](#shadow-filtering)) |
| `minCasterTexels` | 0 | 0 to 64 | Smallest caster drawn into a face or cascade |

- A change of size, or of the cascades, frees every map of the kinds it changes in that call (`ShadowMapPool::reshape`);
  new ones are made at the new shape by the frames that need them. A light holds no view of a map, only the extent the
  quality gives (`Light::getShadowMapExtent`), and the freed images wait in the deferred destruction queue for the
  frames in flight. Setting a quality also lets every pool that ran out of memory try again.
- The texel sizes the biases, the cascade snapping and the filter radius use follow the size in use. The radius stays a
  count of texels, so a coarser map is softer as well as coarser.
- `minCasterTexels` leaves out a render object whose bounds' diagonal is under that many texels: a cascade's texel, or a
  spot's or point face's texel at the box's nearest point to the light (`isSmallShadowCaster`). Objects of unknown
  bounds are always drawn, and so are volume surface chunks, which are pieces of one surface.

A view can do without the sun's shadows (`ViewConfig::directionalShadows`, `View::setDirectionalShadows`): it fits no
cascades and builds no lists for them, and its directional lights read as lit, on rasterized surfaces and in its fog,
ray traced or not. The directional maps are freed once no view wants them.

## Lighting detail

`LightingDetail` (`EngineConfig::Rendering::lightingDetail`, `LightingManager::setLightingDetail`) `noSpecular` leaves
the highlights out of every rasterized light loop, by a flag in the view's camera block
(`CameraUniform::specularHighlights`). Ray traced shading keeps them.

## Shadow map pool

Lights own no shadow map. `LightingManager` holds a `ShadowMapPool` per light type and lends its maps for one frame to
the lights chosen for it ([below](#which-lights-get-a-shadow-map)), the light of map m drawing into map m of its pool.

- `ShadowMapLimits` (`EngineConfig::Rendering::shadowMapLimits`, `LightingManager::setShadowMapLimits` at runtime) is
  the most maps of each type, and so the most memory: at the default [quality](#shadow-quality) 24 MiB per point light,
  4 MiB per spot light and 64 MiB per directional light. The default is 16, 16 and 4 (704 MiB). Lights beyond a limit
  have no shadow in raster; ray traced shadows need no map.
- The limits go up to `GpuCapabilities::maxShadowMaps`, past which they are refused (`std::invalid_argument`, which
  names the maximum). It is 256, 256 and 64 on a device that can bind that many, and otherwise what
  `maxShadowMapLimits` (`lights/ShadowMapLimits.h`) gives from its sampler, sampled image and per stage resource
  limits: never below the defaults, the maps taking half of what a reserve for the other bindings leaves. The lighting
  set's arrays and the shadow arrays are sized to it once; it says nothing about how much memory there is.
- Each map has a memory allocation of its own, so even the ceilings (576 maps) stay well within the 4096 allocations
  a device may be limited to.
- When there is no memory for a map ([running out](resources.md#running-out-of-memory) in any of its three ways), the
  pool keeps the maps it has and reports it once per type on `std::cerr`. The frame goes on with those, going to the
  lights of most impact, and the others have no map. The pool can take the device's last memory, so that a later
  allocation of something else fails with its usual exception. No more maps are asked for, so no later frame retries,
  until `setShadowMapLimits` is called, which tries again even with the same limits. In the few frames after that call a
  failure is tried again each frame, since maps the call freed keep their memory until the frames in flight end. As a
  failure stands, each attempt is worth a wait for the GPU to get memory back (`MemoryRecovery::reclaim`): one frame
  per type, or those few after the call, can hitch, and no others. A driver that pages device memory instead of
  failing (common on Windows) never gets here; the limits are what bound the memory there.
- A map is made when a frame needs it, or ahead of that, one a frame, while there are more shadow casting lights than
  maps, wherever they are: making many at once stalls a frame, which would show when the camera turns to them. It is
  freed after `s_shadowMapIdleFrames` rendered frames in which there are too few such lights to use it, one a frame
  (`ShadowMapUsage`, headless test `lightSelection`), or at once when a limit is lowered below it. Neither
  waits for the GPU: a new image is not transitioned on creation (its first barrier starts from `UNDEFINED`), and a freed
  one is retired. A lowered limit's maps therefore live until the frames in flight end.
- A lent map holds another light's depth until it is drawn, so maps are lent only in a frame that draws them
  (`RenderingManager::drawsShadowMaps`: raster, never ray traced), and every lent map is
  cleared and drawn before any pass samples it. In other frames no light has a map.
- The shadow map bindings are partially bound: the entries past the maps in use may name a freed map while a frame in
  flight has the set bound, and no lookup reads them.

## Which lights get a shadow map

A frame gives at most as many shadow maps of each type as the [limits](#shadow-map-pool) allow.
`lights/LightSelection.h` holds the one rule for choosing among more casters (headless test `lightSelection`), and
`LightingManager::update` applies it once per frame. The maps go by how much the lights' shadows matter in the picture
([below](#which-shadows-matter)). A light without a map is lit all the same, unshadowed in raster.

- With no more casters than maps, each that matters has one, and its shadow is shown in full.
- Otherwise the best scored have them, ties going to the one submitted first. A chosen shadow has a strength: 1 from
  the score of rank three quarters of the limit up, falling to 0 at the score of the best caster left out. So a shadow
  is at 0 when its map goes to another light, and nothing pops as the camera moves, while the best three quarters stay
  full. With a limit of one map there is no better rank to fade toward, so its shadow is always asked for in full.
- The fade needs scores that differ: when more than a quarter of the limit, up to the cut, score the same (equal lights
  equally far from the camera), they are full or off. Going from as many casters as maps to one more also starts the
  fade at once, for the casters below three quarters. Where the scores around the cut lie close together, a fade is
  complete within a small camera move.
- What is shown follows over [time](#fading-over-time).

The lights with a map (`getShadowedPointLights`, `getShadowedSpotLights`, `getShadowedDirectionalLights`) stay until
the lights are cleared. A frame with no rendered view does not choose.

### Which shadows matter

`lights/ShadowImpact.h` rates a shadow casting light against the rendered views (headless test `shadowImpact`):

- Its shadows can only appear in a sphere: for a point light its effective shadow range around it, for a spot light the
  smallest sphere around its cone, which ends at the light's range or else flat at the shadow range.
- Its visibility in a view is 1 while the sphere's center is inside the frustum the view culls to, and falls to 0 as the
  center gets a radius outside a plane, where the sphere no longer touches it.
- Its impact is visibility times brightness times `ln(1 + R * R) / (1 + d * d)` for a light of range `R` at distance `d`
  from the camera (its falloff summed over what it covers), or times `1 + 1 / (1 + d * d)` for one without a range (it
  lights the whole picture, and nearness only separates equal lights). The best over the views counts. A directional
  light's impact is its brightness.
- A light of impact 0 (no view can see its shadows) gets no map, even when maps are free, and is drawn like any light
  without one; ray tracing still traces its shadow. With more casters than maps it is ranked with the others all the
  same, and dropped afterwards, so that the number of casters, which the fade depends on, does not change as the camera
  turns.
- Only what a view shows samples the maps (raster surfaces and their fog), so nothing loses a shadow. Fog starts at
  the near plane's distance along each ray, so toward the corners it begins slightly before that plane, and a light
  reaching only there has no shadow in it; this could show only with a distant near plane. A new kind of lookup
  outside the frustum would have to widen this rule.

The maps in use therefore change as the camera turns, but the pool holds one for every caster it can
([above](#shadow-map-pool)).

### Fading over time

The ranking can change faster than the eye should see: the fade by score can finish within a fraction of a degree of
turning. So what it asks for is only a target, and `lights/ShadowFade.h` (headless test `shadowFade`), one per type,
moves what is shown toward it:

- A shown shadow strength changes by at most the frame time over `s_shadowFadeSeconds` (0.25 s), the time from the call
  before to `LightingManager::update`, cut to 0.1 s. The shown strength is what goes in the uniform.
- A light keeps its map until its strength is 0, even when the ranking no longer chooses it, so a map changes hands
  unseen and there are never more maps than the limit. Free maps go to the chosen lights without one, those of most
  impact first, which fade in from 0.
- A light that no view can see (impact 0), stopped casting, or is no longer submitted gives its map up at once.
- A light that was any of those in the frame before shows its target at once, given a free map, and so does every light
  in the first frame that draws maps, after a frame that drew none, after the limits change and when a map of its type
  could not be made. So a still scene looks the same from its first frame, and `setCastsShadows` and
  `setShadowMapLimits` take effect in the next frame.
- A camera cut is not told apart. Lights the old view could not see show at once, given a free map, and those the new
  one cannot see drop out, so only lights seen from both places fade to their new strengths, over 0.25 s.

Lights are told apart by `Light::getId`, which is never reused.

## Directional lights and cascades

- A `DirectionalLight` (`createDirectionalLight`; a sun with a direction and no position or range). Up to 4 casters
  have a shadow map by default (`ShadowMapLimits::directionalLights`), the brightest
  ([above](#which-lights-get-a-shadow-map)): cascaded, with
  `setCascadeCount` (1 to 4, default 4), `setShadowDistance` (default 100, cut to the camera far plane) and
  `setCascadeSplitLambda` (default 0.75, log/uniform blend).
- The cascades are fitted per view. `Renderer3D::updateSceneData` calls `DirectionalLight::fitCascades` for each view
  and each shadow-casting light; the fit is a value (`DirectionalCascades`), not light state. It fits each slice of
  that view's camera frustum (`fitShadowCascade` in `DirectionalShadow.h`, pure math with a headless test) with an
  orthographic box around the slice's bounding sphere, so its size ignores camera rotation, centered on a texel grid
  in a fixed light basis, so the map doesn't shimmer. The depth range reaches back to the nearest shadow caster, so
  casters outside the slice still shadow it.
- The map is one depth 2D array of `maxCascades` layers ([shadow quality](#shadow-quality): 2048 and 4 by default,
  64 MiB per light with a map, whatever the light's count), at binding 7 of the lighting set. Views share the frame's
  buffers, so each view records the directional shadow array with its own cascades
  (`LightingManager::recordDirectionalShadows`, in `Renderer3D::recordViewUniforms`); the light entries and the
  descriptor writes stay in `update`. Every raster view then renders its cascades into the one map array
  (`LightingManager::renderDirectionalShadowMaps`, a "Directional shadow maps" span in the view) before its passes
  sample it, so the maps are rewritten for each view. A ray traced view traces its shadows, its fog's too, so
  no cascade is fitted for it and no cascade list is built: its array carries no cascades. The cost is
  the directional passes per raster view; the point and spot maps are rendered once per frame.
- Each cascade of each view draws its own culled list (`s_maxShadowCascades` lists per light and view), and the lookup
  takes the first cascade containing the fragment, blends into the next over 5% of the cascade edge, and fades to lit
  over the last 10% of the shadow distance, measured from the camera position rather than as view depth like the
  splits (fragments beyond it are lit).
- The caster reach has no limit, so one huge or distant caster stretches every cascade's depth range (precision only;
  the bias scales with the map's texel, so it does not follow the depth range). Traced shadow rays along it have no
  end.

## Point light shadows

A point light renders its cube map one face at a time (a 2D view per layer, `ImageResource::getFaceImageView`), each
face drawing only its own culled list with `Shadow.vert` and no fragment shader
([cut-out casters](rendering.md#alpha-cutout) aside, in every shadow map type): the face's view-projection is
pushed, and the depth is the hardware's, reversed (near plane 1, shadow range 0,
`PointLight::getLightViewProjectionMatrices`) so 32-bit float depth stays precise across the range.
`pointLightShadow` in `SceneLighting.glsl` rebuilds that depth from the major-axis distance (the near plane comes in
the light's shadow entry), treats fragments past the range's sphere (what the casters are culled to) as lit, and samples
with a greater-or-equal comparison sampler of its own.

## Cloud shadows

With ray tracing on, a cloud shadows objects and volume surfaces alike, softly and in its own shape, from every kind of
light. `rayTracing/CloudShadow.glsl`'s `cloudTransmittance` marches the cloud between the hit and the light in
`cloudShadowSteps` fixed steps, sampled at their middles, and returns 1 minus the opacity a view ray would give that
stretch before its horizon fade (the `cloudMarch` check compiles it). The hit shader asks for the solid shadow first and
marches only for a light that is not blocked, that shines on the hit and, on objects, that `isShadowWorthTesting` kept.
It then blends the shadowed and lit results by it. Foliage takes no shadows. Raster draws no cloud and casts no shadow
from it.

The steps are few, so detail finer than a step is smoothed only roughly: at a high noise frequency the shadow follows
the cloud's large shapes but not its fine ones. Like the cloud itself, the shadow ends sharply at the faces of the box
where the noise reaches them.

## Shadow bias

- One world-space scheme for all three light types, with no depth bias: the lookup position is the fragment moved
  along its unit shading normal by `normalOffset` texels and toward the light by `constant + slope * tan(theta)`
  texels (tan clamped to 10), `shadowLookupPosition` in `common/Lighting.glsl`, mirrored by `ShadowBias.h`.
- A texel is the world size of one shadow map texel at the fragment: point `2 / mapSize` times the major-axis depth,
  spot `2 * tan(fov / 2) / mapSize` times the depth along its axis, directional the cascade's `2 * radius / mapSize`
  (`ShadowCascade::texelSize`).
- `Light::setShadowBias` (`ShadowBias`, in texels; the defaults live in `ShadowBias.h`) sets the three terms per
  light, and they travel in each shadow entry's `bias`; the lookups take the unit shading normal.

A shadow map holds each caster at the [level of detail](rendering.md#levels-of-detail) every view draws it at, so a
surface is compared with its own depth and the bias needs no room for the distance between levels.

A [cut-out object](rendering.md#alpha-cutout) casts the shadow of its cut-out shape, raster and traced.

A [two-sided object](rendering.md#two-sided-objects) casts from both faces, and as a receiver its offsets follow the
normal turned toward the viewer. Its unlit face looks away from the light, so it takes no diffuse from it.

## Shadow filtering

- Lookups are filtered (PCF) and the callers blend the lit and shadowed results by the returned fraction rather than
  thresholding it. Each lookup averages up to 16 taps (`s_shadowFilterTaps`; `ShadowQuality::filterSamples` picks 16,
  4 or a single lookup without the disc) of a Poisson disc, rotated per pixel by
  interleaved gradient noise, laid in world space on the plane facing the light and slid along the light onto the
  receiver's plane (so a surface the light grazes doesn't shadow itself; the slide is clamped like the slope bias,
  `receiverPlaneTapOffset` in `ShadowFilter.h`).
- The disc radius is `Light::setShadowFilterRadius` texels (0 to 64; default `s_defaultShadowFilterRadius` in
  `ShadowFilter.h`, which mirrors the offsets; carried in each shadow entry's `filterRadius`); radius 0 is one
  hardware 2x2 comparison sample. The headless test `shadowFilter` also reads the shader's own copies of the disc and
  constants out of `SceneLighting.glsl`.
- [`filterSamples`](#shadow-quality) 4 stops at the four rim taps taken first. With 1 the CPU writes every
  `filterRadius` as 0 (`sampledShadowFilterRadius`): a shader test of the count made the deferred lighting about a fifth
  slower at all counts.
- Directional lights filter within the chosen cascade with its own texel.

## Light tiles

For each view that reads them, `LightingManager::prepareLightTiles` and a compute pass find which point and spot lights
can reach each part of the screen. The readers are the shaders that include `shaders/common/LightWalk.glsl` without
`VKE_LIGHTS_UNTILED`, and the [debug views](rendering.md#scene-color-and-the-post-chain). A view reads them when it
rasterizes a surface that walks them, or lights one in its [deferred lighting pass](rendering.md#deferred-shading)
(`Renderer3D::drawsWithLightTiles`), has [fog](#fog) or shows one of those views. Ray tracing rasterizes no such
surface, so a traced frame without fog or a debug view builds and records nothing. The buffers are given up after 120
frames in a row without a reader.
`lights/LightTiles.h` holds the math and the layout of a view's data, `shaders/common/LightTiles.glsl` mirrors it
(headless test `lightTiles`).

- A view's data holds only the lights whose [view mask](rendering.md#view-masks) includes it.
- The lights with a range that can reach the view are ordered by view depth, the points and then the spots. Each
  type has 64 depth bins, logarithmic over the depths those lights reach within the near and far planes, each holding
  the first and last ordered index of the lights that reach it. A depth outside them is in an end bin.
- Every screen tile of 32x32 pixels has a mask of one bit per ordered light. A fragment walks the lights without a
  range, which are in a list of their own, then the set bits of its tile's mask between its bin's indices
  (`startLightWalk` and `nextLight`; `walkLightTile` is the masked part on the CPU). A mask cannot overflow, so no light
  is dropped, and its size needs no readback.
- Each fragment walks on its own: merging the masks and bin ranges across a subgroup, so that its lanes read the same
  lights in step, made every measured scene slower.
- A shader finds the view's words through `lightTileBase` in the camera block, recorded for each view, and the tile
  through `gl_FragCoord` (the deferred lighting pass through the G-buffer pixel it lights), clamped to the view since a
  helper invocation can lie outside it. The tiles are built from the
  view's jittered projection and its own extent.
- A walk holds only for the world space point its pixel shows, within the depth planes the tiles were built with: a
  light that only reaches points outside them is left out. The fog, with no `gl_FragCoord`, takes each froxel's pixel
  from the direction to it (`lightTilePixel`). `Crosses.frag` shades in object space, so it walks every light
  (`VKE_LIGHTS_UNTILED`).
- A froxel's distance is along its ray, so its depth can be less than the near plane toward the corners, and past the
  far plane when the planes are close together. A view with fog therefore builds its tiles between depth planes widened
  to hold every sample point of the fog's range (`coveringRayDistances`). That bins the same lights a little
  differently for its surfaces, which changes no result.
- The tiles cover only points inside the view, so a reading shader must not walk them for a secondary ray hit (a
  mirror, glass, traced foliage), which can lie outside it.
- A light's bound is its range sphere, for a spot light too: outside its cone a spot light still adds its ambient, so
  a cone bound would be wrong.
- The view matrix may scale or mirror: the sphere's radius in view space is the range times a bound on the most the
  matrix lengthens a vector (1 for a rigid view).
- On the CPU each light gets the tile rectangle of its sphere's projection, cut at the near plane, and the cone from
  the eye around the sphere. The compute pass sets a tile's bit when the tile is in the rectangle and its cone meets
  that cone. Both are widened by a pixel, against rounding between this math and the rasterizer's, and the GPU's
  masks differ from the C++ mirror's only where the two cones touch to within float rounding.
- A frame's views share one device-local buffer per frame in flight, each with its own region (`LightTileBuffers`):
  the CPU writes the lists into a staging buffer, which is copied in, and the compute pass writes the masks after
  them, so a reader needs one storage buffer binding (binding 11 of the lighting set) and the view's first word. All of
  it is recorded before the first view's passes. With no ranged light in view there is nothing to mask and no dispatch.
- A view's region is 280 words, 9 per ordered light and, per tile, one word per 32 ordered lights. At 1920x1080
  (2040 tiles) that is about 10 KB for 16 lights, 37 KB for 128 and 290 KB for 1000, before the buffers round up to a
  power of two. A buffer past `maxStorageBufferRange` is [refused](#what-a-light-costs).
- Measured with `manyLights` at 1920x1080, one view, half point and half spot lights: the "Light tiles" GPU span is
  about 0.008 and 0.012 ms for 16 and 128 lights, and the CPU's about 0.005 and 0.015 ms. Tiles of 16 pixels walk
  about an eighth fewer lights for four times the mask memory, and tiles of 64 about a fifth more (the `lightTiles`
  test's grid of 1024 lights, with the tile size changed).
- The same scene with fog, half point and half spot lights: walking the tiles, the fog's passes take about 0.09 ms for
  128 ranged lights (0.21 testing every light in the inject pass) and 0.071 ms for one (0.065). A traced view pays the
  tile pass as well. Swordferns with 128 ranged lights went from 0.50 to 0.12 ms, but where nearly every light reaches
  every leaf the walk costs more than a plain loop: up to a quarter more with 128 lights without a range.
- Lit once per particle, 12 million smoke particles with 128 ranged lights take 4.6 ms where lighting each pixel took
  30 ms (far view, 1000x600).

## Light hierarchy

A ray traced hit can lie anywhere, so the [light tiles](#light-tiles) cannot serve it. For ray traced frames with more
point or spot lights than there are cull entries, `LightingManager::prepareLightHierarchy` builds a tree of bounds over
the point lights with a range and another over the spot lights, so a hit finds the lights that reach it without
testing every light. `lights/LightHierarchy.h` holds the build and the layout, `shaders/common/LightHierarchy.glsl` the
walk (headless test `lightHierarchy`, which compiles it as C++), and `rayTracing/HitLights.glsl` gives it to the hit
shaders.

- A node is 32 bytes and a leaf holds one light: its position, squared range and index in its type's light buffer. An
  interior node holds the box around its lights' range spheres; a spot light is its sphere too, since it adds ambient
  outside its cone. n lights make 2n - 1 nodes.
- Nodes are in depth first order with a skip link, so a walk is one index and no stack: a node that holds the point
  leads to the next one, any other to the first node past its subtree.
- A walk of one type gives the lights without a range, then the tree's, and the index only grows. So `object.rchit`
  keeps a subgroup's shading together: each invocation walks on its own, and shades its next light once no other has
  one earlier in the walk, which traces nearby hits' shadow rays toward the same light at the same time. The volume
  surface and foliage hits walk on their own.
- It never misses a light that adds anything. A leaf holds a point within its squared range times 1.0001, as the
  test of a cull entry does, and each box is wide enough for that in float math. A range whose square overflows holds
  every point. A caller that walks with a point other than the one it shades tests the light again at that one.
- One buffer per frame in flight holds the point lights' nodes, the spot lights' nodes, and then the indices of the
  lights without a range, points and then spots, which a hit walks whole. It grows as the light buffers do
  (`MappedStorageBuffer`), is read through its device address, so it takes no descriptor binding, and the metadata
  block holds that address and the four counts. An address of 0 says there is none: `update` leaves it so, and a frame
  that is not ray traced builds and allocates nothing. The buffers are kept after ray tracing is turned off.
- Each split is the one of least summed box area times light count among 8 bins along each axis (a binned surface area
  heuristic). A median split built about twice as fast and a Morton order split about four times, but a point's walk
  then visited up to a quarter more nodes, the most with lights in clusters. It is deterministic and allocates nothing
  once warm.
- It is built on the render thread (CPU profiler span "Light hierarchy"). In Release, half point and half spot lights
  take about 0.2 to 0.4 ms for 1000 and 2.5 to 4.5 ms for 10000 (the `lightHierarchy` test, which prints them with the
  nodes a walk visits).
- The cull entries stay while every light has one: at those counts the tree is no faster. Trace time in ms at 64 point
  and 64 spot lights with `tests/manyLights`, entries against tree, on an RTX 3070 Ti in Release: 0.63 against 0.64, and
  0.43 against 0.50 with `--inside`. Swordferns with 8 of each take 0.25 against 0.29. The step at the switch is small:
  65 of each trace in 0.65 ms against 0.63 for 64, and in 0.49 against 0.44 without shadows.
- Past them it pays. With 500 point and 500 spot lights (`manyLights`) a trace takes 3.6 ms against 14.1 testing every
  light, and with `--light-range 4` 0.30 against 12.8.

## Fog

The volumetric fog's inject pass ([rendering.md](rendering.md#volumetric-fog)) walks the [light tile](#light-tiles) of
each froxel's sample point. It includes `SceneLighting.glsl` with the
lighting set at set 1, so attenuation and the spot cone are the surfaces' own, and the set's bindings it reads are
visible to compute.

In a raster view all three shadow lookups are the surfaces' own too, with every filter radius taken as 0 and the noise
coordinate fixed (`VKE_SHADOW_SINGLE_TAP`, `VKE_SHADOW_NOISE_COORD`), and the shadow map barriers include the compute
stage once a raster view has had fog (`LightingManager::sampleShadowMapsInCompute`).

A ray traced view's fog casts one shadow ray per froxel and light that casts shadows instead. It has no shadow range,
shadow distance or map limit, like traced surfaces, so it matches raster fog within them; its shadow edges are
unfiltered at the froxel, foliage and clouds cast no shadow in it, and a view with directional shadows off keeps them
off in its fog.
