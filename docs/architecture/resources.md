# Resources and GPU memory

The root `AGENTS.md` summarizes this topic and links here. Read this file before changing the code it describes,
and update it in the same change when that behavior moves. It covers `AssetManager`, materials, fonts, descriptor
allocation, textures' mip levels, the derived data cache, `Mesh` and the upload queue, device memory and deferred
destruction.

## AssetManager

- `AssetManager` loads and owns textures (`Texture2D/Texture2DArray/3D/Cubemap/Glyph`), models, `RenderObject`s,
  fonts (`Font`), smoke and particle systems, clouds and volume surfaces ([volume-surfaces.md](volume-surfaces.md)).
  It manages descriptor set layouts and a pooled descriptor allocator.
- An asset file that cannot be loaded throws `std::runtime_error` with its path and the reason. Image files are read
  through `loadImageFile` (`textures/ImageFile.h`, engine-independent), which refuses an image over the device's
  limit, naming both sizes, before decoding it; nothing is downscaled. Cube map faces must be square and of one size,
  and 3D textures and glyph atlases (`GlyphAtlasLayout.h`) are held to their limits the same way. The `imageFile`
  check covers the reader, the face rule and the atlas layout.
- A `Model` comes from a file via Assimp (`importModel` in `ModelImport.h`, engine-independent and covered by the
  `modelImport` check), which merges every mesh of the file into one vertex and index array, so a model stays one draw
  and one BLAS. Only triangle faces are kept, a missing texture coordinate is zero, a missing normal is up, and a
  file with no meshes or no triangles throws `std::runtime_error`. So does a glTF file with a skin that leaves out
  `inverseBindMatrices`: it is valid, but Assimp 6.0.6 crashes on it, so `readModelScene` refuses it until a release has
  the fix. A glTF file may percent-encode the name of a buffer
  file (`crate%20data.bin`): `ModelIOSystem` opens the name as written and, only when there is no such file, decoded
  once, if that is a file inside the model's folder, links followed (`modelReferences` check). The path the
  application gives is never decoded. A model also comes from
  `AssetManager::createModel` with vertices and triangle indices held in memory (validated, `std::invalid_argument`
  otherwise), with the same buffers and BLAS as a loaded one.
  `Model::getBounds` gives a model's local-space bounds, and `Model::isDoubleSided` whether the file marks a material
  double-sided (`AI_MATKEY_TWOSIDED`; any mesh counts, since they draw as one). The application decides what to do
  with it ([two-sided objects](rendering.md#two-sided-objects)). `Model::getAlphaCutoff` likewise reports a glTF
  `MASK` material's cutoff (the largest of them; 0 without one), for [alpha cutout](rendering.md#alpha-cutout).
- Loading splits where the device is first needed. `readModelFile` (`objects/ModelFile.h`, engine-independent, same
  check) imports the file and measures its bounds and texture coordinate density into a `ModelFile`, and `Model`'s
  constructor uploads that. `AssetManager::readModelFile` uses nothing of the engine, so an application may read many
  files at once on threads of its own (each read has its own Assimp importer), then pass each to
  `AssetManager::loadModel(ModelFile)` on the frame thread. `loadModel(path)` does both. A `ModelFile` built by
  hand is validated as `createModel`'s input is.
- `readRiggedModelFile` (`objects/RiggedModelFile.h`, engine-independent) reads a file as a skeleton with rigid parts
  instead, and `modelFileHasRig` says whether a file has animations or a skinned mesh. Every node is a bone, depth first
  and so after its parent, with its rest as a rotation, a translation and one scale, negative for a mirror; the
  orientation is part of the root's. The meshes of a bone merge into one part, in the bone's space. A skinned mesh is cut
  into parts: each triangle goes whole to the strongest joint of its first vertex, so blended joints show gaps. Joints
  are found by node name, the first of a repeated one; an unnamed node is named by its place in the file. What is not
  kept as it is (non-uniform scale or shear, blended or missing weights, a repeated name, a skinned mesh on several
  nodes) is listed in `warnings`. So are the defects of a skin that show only once it is posed (`objects/RigDefects.h`):
  vertices of more than four joints, weights that do not add up to 1, a split vertex whose copies are weighted
  differently, triangles between vertices that share no joint, and an inverse bind matrix that flattens. None is
  refused. Vertices are compared within one primitive, so a tear between two of them is not found.
  `AssetManager::loadRiggedModel` says the warnings on `std::cerr`.
  A file with more than `maxRigBones` (256) nodes, or a joint outside the scene, throws
  `std::runtime_error`. The `riggedModelImport` check covers it.
- The bone and clip types (`BoneTransform`, `RigBone`, `RigClip`) and their limits are in `objects/RigBones.h`, which
  needs only glm and the standard library, so an application can use them without Vulkan's headers (`rigBones` check).
- `objects/RigPose.h` (engine-independent, same check) is the math of poses: `resolveModelPose` puts bones relative to
  their parents into model space, `rigPartFile` gives one part of a rigged model file as a `ModelFile`, and
  `partMatrix` places it where its bone is. A mirroring matrix would show a one-sided part inside out, as the facing
  comes from the winding, so where the rest pose has the bone mirrored the part's geometry is a copy reflected through
  the bone's origin, which `partMatrix` undoes.
  A pose replaces the rest, and most files' bones are turned at rest, so a rotation given alone snaps a bone out of its
  bind orientation. `turnFromRest` puts a turn on top of the rest, in the bone's own axes, and `angleFromRest` measures
  how far a pose has turned a bone from it, 0 at rest.
  `blendPoses` (the weighted mean of any number of poses, or from one to another) and `layerPose` blend poses relative
  to the parents, before `resolveModelPose`, so bones turn about their joints and limbs keep their length. A layer goes
  over its base by one weight times a weight per bone; `subtreeWeights` makes that mask for a bone and all below it.
- `objects/RigSkin.h` (engine-independent, same check) is the math of a mesh that several bones bend: linear blend
  skinning, as glTF defines it. A `SkinVertex` beside each `Vertex` names its four strongest joints, with 16 bit weights
  that add up to exactly one (`packSkinVertex`); the `Vertex` stays as it is, since the ray tracing shaders read it. A
  `SkinJoint` is a bone with an inverse bind matrix. `resolveSkinMatrices` makes a matrix per joint, `skinVertex` puts a
  vertex in the pose, and `skinnedBounds` gives a box around all of them from the joints' own boxes, without reading a
  vertex.
- `objects/RigSmoothing.h` (engine-independent, same check) works out at load what smoothing makes of a posed mesh. A
  `SmoothingMesh` takes the vertices at one position, but for rounding, that follow the same joints alike as one point,
  so a seam does not open and touching lips do, and has each point's neighbors. Smoothing is passes that move each point
  to the mean of its neighbors, which spreads a bend by the root mean square of the edges' lengths
  (`measureSmoothingStep`) times the square root of the passes, so one count for all meshes would smooth a coarse one
  too far and a fine one too little. `countSmoothingPasses` takes the distance instead. One count serves a whole mesh,
  so the reach is shorter where it is finer than on average and longer where it is coarser. It does not join shells
  that share no points, so `loadRiggedModel` warns where the open edges of two lie along each other as one surface's
  would (`describeSplitShells`, `objects/RigDefects.h`). Closed shells, ones farther apart than a tenth of an edge,
  layers such as cloth and its lining, and ones that follow other bones there are meant to be separate, and two edges
  of one shell may be lips.
- No pose runs a pass: each is a sum, so `makeSmoothedSkin` runs them once on the mesh at rest, for every joint by
  itself, and a smoothed point is a sum over the few joints near it. Most vertices have one joint near and stay as they
  are. What the passes take from the shape at rest is an offset, to be turned with the point's joints. `SkinGeometry`
  does this for a skin with a `RigSkin::smoothingReach`, and the [skinning pass](rendering.md#skinned-rigs) draws it.
- A skin that is kept whole also has the file's shape keys (`RigSkin::shapes`, read by `objects/RigShapeReader.h`): each
  morph target of each mesh, with its name, its mesh's node and its weight at rest. Every vertex has a range of
  `ShapeDelta`s, only of the shapes that move it, so a face's shapes cost the vertices of the face. `shapeVertex`
  (`objects/RigShapes.h`) adds them up before `skinVertex`, and `skinnedBounds` grows a joint's box by how far each
  shape takes the joint's vertices (`ShapeReach`), times its weight. A clip's `shapeTracks` have the weights at each of
  its samples, with every key taken as linear and none below 0, as Assimp gives no more. Of rigid and cut meshes, shapes
  are dropped with a warning. `RiggedObject::setShapeWeights` takes a weight for each of `RiggedModel::getShapes`, and
  the [skinning pass](rendering.md#skinned-rigs) applies them.
- With `SkinnedMeshes::keep`, `readRiggedModelFile` does not cut skinned meshes but merges them into one
  `RiggedModelFile::skin` (`objects/RigSkinReader.h`): a geometry, its `SkinVertex`es and its joints, which meshes of
  one skin share. Each mesh is moved to where the rest pose has it in model space and its inverse bind matrices take
  that back, so meshes bound in other units merge, and bounds, texture density and the errors of levels are in the units
  that are drawn. Its defects are warned of as when it is cut, and rigid meshes stay parts.
- A file's skin is uploaded once as a `SkinGeometry` (`objects/SkinGeometry.h`), which nothing draws: its vertices at
  rest, their `SkinVertex`es and its indices. Each `RiggedObject` has a `Model` over it with vertices of its own, which
  the [skinning pass](rendering.md#skinned-rigs) writes, so every pass draws, picks and culls it as any other model. It
  is a draw of its own and stays whole in device memory. Its bounds are
  worked out (`skinnedBounds`) when the renderer has the rig take a new pose; `setPose` does nothing for the one the rig
  already has.
- Where levels of detail are on, `loadRiggedModel` makes those of the skin too, or reads them from the cache, before it
  uploads the skin: `orderSkinByLevels` (`objects/SkinLevels.h`, headless test `riggedModelImport`) puts the vertices of
  the coarsest level first. A skin loaded while they are off has none later either. A mesh of 10,000 vertices takes
  about 30 to 50 ms the first time.
- `AssetManager::loadRiggedModel` uploads each part as a `Model` of its own (`objects/RiggedModel.h`), and
  `loadRiggedObject` places one (`objects/RiggedObject.h`): a `RenderObject` per part, all of one material, which the
  application never sees. Its transform and surface setters and `setPose`, which takes the bones in model space, go to
  every part and allocate nothing. Rigs share nothing that holds a pose, so a frame draws any number of them, of any
  skeletons, each in its own (`riggedModel --mixed --pick` checks it). A pose that mirrors a bone its rest does not, or
  the other way round, and an object scale that mirrors, draw one-sided parts inside out. A part edited after its file
  was read cannot be read from the file again, so its levels stay (`ResidentLevelsStatus::sourceFailed`) once both [the
  CPU's copy](#the-cpus-copy) and the cache entry are gone.
- Its animations become `clips` (`objects/RigClipReader.h`, engine-independent), resampled at `sampleRate` (30 a second
  by default), raised so that a whole number of intervals fills the duration. A bone a clip moves has its whole local
  transform at every sample, which replaces the rest, with neighboring rotations in one hemisphere; other bones have an
  empty track. Step, linear and cubic spline keys are followed. Channels find their bone by node name, as joints do.
  Non-uniform scale and channels of a name the scene does not have are dropped with a warning. A file of
  animations without meshes gives bones and clips and no parts. A key that is not finite, or a clip of more than
  `maxClipSamples` (65536) samples, throws. Nothing plays them.
- A `Model`'s vertices and indices are copied from one staging buffer in one submission, which also builds the BLAS on a
  device that ray traces, and whose barrier covers every later reader: draws, builds and the hit shaders, which read
  the buffers through `getVertexBufferAddress` and `getIndexBufferAddress`. A second submission copies the BLAS into one
  of its compacted size, which the first one's query gives, and the original goes. That is skipped when it would save
  less than 64 KiB (`s_minCompactionSaving` in `ModelBuffers.cpp`), and when there is no memory for the copy the original
  stays. So creating a model waits for the queue at most twice: once without ray tracing or for a BLAS not worth
  compacting. A `Mesh`'s BLAS, the static shadow BLAS and foliage's are not compacted.
- A `Model` of enough triangles gains [levels of detail](#levels-of-detail) some frames after it was created.
- A `RenderObject` is a model, a transform and a shared `Material`; it has no uniform buffer or descriptor set of its
  own.
- A `Material` holds a texture and specular map with the descriptor set that binds them. `AssetManager` keeps one per
  (texture, specular map) pair (weakly, so it lives as long as a render object uses it), and draws bind a material's
  set only when it changes.
- A render object also has a [texture transform](rendering.md#texture-transform), which moves and scales its material's
  textures over its model.

## Fonts and text

- `AssetManager::registerFont` names a file; `getFont(name, size)` builds and keeps one `Font` (a glyph atlas) per pair
  and throws `std::runtime_error` for a name that was never registered.
- `Renderer2D` holds its font in `FontSelection`: `textFont` and `textSize` look the font up first and commit only on
  success, so a failed call changes nothing. A size of 0 throws `std::invalid_argument`. `textSize` before any
  `textFont` only stores the size, and `text` before any `textFont` throws `std::logic_error`.
- `text` takes UTF-8 (`decodeUTF8` in `Utf8.h`, engine-independent). Each maximal ill-formed subpart becomes one
  U+FFFD, which a font without that glyph draws as `?`. Any other glyph the font lacks is skipped.
- The headless checks `utf8` and `fontSelection` cover both.

## Particle emitters

- `ParticleEmitterDescription` (`ParticleEmitterDescription.h`) is plain data describing an emitter: capacity, rate,
  bursts, shape, ranges, curves over life, forces, sprite and blending. `findParticleEmitterProblems` lists every
  problem with one and `validateParticleEmitterDescription` throws `std::invalid_argument` naming them all.
- `ParticleEmitterClock` turns the seconds the application supplies into emission counts: rate emission with the
  fraction carried to the next step, bursts, looping or a single cycle, not capped at `maxParticles` (a long step
  keeps its rate for `trimParticleSpawns`). It reads no wall-clock time and holds no particles.
- Both are engine-independent and covered by the `particleEmitter` check. `prewarm` is carried for the simulation;
  the clock does not use it. `SmokeSystem` is separate from both.
- `ParticleSystem` (`AssetManager::createParticleSystem`, which validates and throws `std::invalid_argument`) simulates
  and draws a description on the GPU. The application calls `advance(seconds)` with its own clock (0 freezes the
  system) and submits it each frame (`Renderer3D::renderParticleSystem`); the engine reads no clock. Before compute is
  recorded, `ComputingManager` calls `prepareSimulation` for each submitted system, which writes the step's parameters
  (`ParticleParams.h`, mirrored by `shaders/particles/ParticleParams.glsl`) and picks the input buffer. A system is
  simulated only on frames it is submitted: steps add up and run as one, and `ParticleFrameHistory` finds which of the
  frames-in-flight buffers holds the latest particles.
- A step is two compute passes over a system's `maxParticles` slots (`ParticlePipeline::compute`, one dispatch path
  for every system, four barriers a frame however many systems). The update pass advances the live particles and
  lists every slot as dead or alive in the step's index buffer; the spawn pass gives each spawn a dead slot, so dead
  particles are reused and a full system drops new spawns rather than replacing live ones. The counters
  (`ParticleCounters`, host visible, reset by the host before the step and never read by it) begin with the step's
  indirect draw, whose instance count is the live particles. Nothing is done per particle on the CPU.
- A step moves a particle by one integrator: velocity gains gravity, the constant force and the noise force (seeded
  value noise sampled at the position times `noiseFrequency`, in simulation space), drag divides it by
  `1 + drag * dt`, and the position moves by it times the speed curve at the new age. A spawn catches up over its
  share of the step with the same integrator in equal sub-steps (`PARTICLE_CATCH_UP_RATE` a second, at most
  `PARTICLE_CATCH_UP_MAX_STEPS`, so a spawn older than 32 / 120 s takes longer sub-steps and its drag is coarser).
  `ParticleMotion.h` mirrors it in C++; the `particleParams` check and the `particleSimulation` readbacks compare
  against the mirror. A world-space spawn's position and velocity go through the model, so its scale scales spawn
  speeds.
- A spawned particle starts as old as its share of the step's window, so the spawns of a long step spread over it,
  and its content depends on the seed, the step and its spawn order, not the slot it takes (slots are taken in
  whatever order the GPU's atomics give). `trimParticleSpawns` keeps the youngest spawns at the same rate: none older
  than `lifetime.max`, which would spawn dead, and at most `maxParticles`; a spawn that is past its own lifetime
  takes no slot. When a full system drops spawns, which ones it drops follows the same atomics. A prewarm (looping
  and `prewarm`, while playing, at creation, `restart` and reallocation) spawns at once what the emitter would have
  emitted in the `lifetime.max` before its place in the cycle had it always run (`prewarmSpawns`), spread over that
  time and trimmed the same way.
- A system's buffers for every frame slot share two ranges of device memory, one device local (particles and index
  lists) and one host visible (parameters and counters, in device-local memory when the device can map it, since every
  spawn's atomics touch the counters). The sort list is a range of its own per slot (binding 6 of the system's set,
  which the sort writes per view and the vertex shader reads): an 8-byte entry for each of `particleSortCount` slots,
  the capacity rounded up to a power of two, or one entry while
  [sorting is off](rendering.md#ray-tracing), resized when the slot is next prepared.
- `setExclusionVolumes` gives a system up to `MAX_PARTICLE_EXCLUSION_VOLUMES` boxes in world space
  (`ParticleExclusion.h`, engine-independent) that its particles do not enter, such as rooms under falling snow. The
  update pass kills a particle whose step's path touches one, a frozen step included, and a spawn that starts in one or
  whose catch-up enters one takes no slot. The path is the particle's own motion, not that of a box or of a local space
  system's model. Each step writes the matrices from simulation space to the unit box, inverted in double precision,
  only as many as there are. Particle centers are tested, not quads. The bounds and alive count need nothing: killing
  only shrinks the set.
- `setDescription` keeps the clock's time and the live particles. A different `space` converts them at the next
  step by that step's model (to world) or its inverse (to local, clearing them when it has none), so they stay where
  they were. A different `maxParticles` reallocates the buffers (retired, not waited on) and clears the particles.
  `restart` clears them and starts at time 0.
- The sprite texture is binding 5 of the system's set, partially bound and read only when the description has one
  (`PARTICLE_FLAG_TEXTURED`). Each frame slot binds it when the slot is next prepared, because other slots' sets may
  be in use, and keeps the texture alive until it rebinds, so `release` of a texture a system uses waits for that.
  A destroyed or reallocated system retires the textures its slots bind. Frames are chosen by
  `particleFlipbookFrame` and `particleSpriteUv`, mirrored in `ParticleParams.glsl`.
- A quad's corners come from `particleCornerViewPosition` (mirrored by `cornerViewPosition` in `ParticleParams.glsl`),
  by the description's `facing`: toward the camera, stretched along the particle's motion on the view plane (its
  stored velocity times the speed curve, as `Particle.comp` moves it; `velocityStretch` adds seconds of travel to the
  length), or flat in the world XZ plane.
- `getWorldBounds` is a conservative world-space box around every live particle's quad (`ParticleBounds.h`,
  engine-independent, checked by `particleBounds`), since the particles exist only on the GPU. A particle moves at most
  `particleMaxTravel` from its spawn point: drag only shrinks the velocity, so it is at most the spawn speed plus the
  largest acceleration (constant force, gravity, noise at `sqrt(3)` times its strength) times the age, scaled by the
  largest speed curve value, and a live particle's steps add up to less than `lifetime.max`. `particleMaxHalfExtent`
  adds the farthest a quad corner reaches from its center at the largest size and speed, by facing. A local-space system
  moves its `particleSpawnBounds` box, grown by the travel, by the model and then adds the half extent (quads are sized
  in view space, so the model's scale applies only to a velocity-facing stretch, which follows the whole velocity
  through the model). A world-space system's spawns stay where they spawned, so `ParticleSpawnHistory` keeps the world
  boxes of the recent steps (merging the oldest past 32, dropping those older than `lifetime.max`, with the model's
  scale at the spawn since it scales the spawn speed). `ParticleBoundsTracker` keeps the box over the steps. The live
  particles keep simulating under a new description, so `setDescription` asks `particleBoundsCanGrow` whether any value
  the bound reads (lifetime, speed and size maxima, curve maxima, acceleration, spawn box, space, velocity facing and
  its stretch) grows past the bounding description (the current one, or an older, wider one while its particles live).
  If one does, the box is unknown and the system is drawn in every view until simulated time passes the larger of the
  bounding and the new `lifetime.max`; if none does (a color, texture, blend or rate change, or a shrink), the bounding
  description stays for its `lifetime.max` after the change, since it holds any mix of the two. A space conversion and
  a non-finite box also withhold the box. Both boxes carry a margin of 1e-4 of their farthest coordinate
  for the shader's float rounding.
- `getAliveCount` is read back when the frame slot comes around again, from a copy of the instance count made after
  the spawn pass into the system's [readback buffer](#device-memory), so it is up to the frames in flight late while
  the system is submitted every frame, and 0 right after a restart or reallocation; a
  readback older than one already taken is dropped, so the count never steps back. `isFinished` also waits for spawns
  not yet simulated and for the count to settle (a readback taken from a step after which nothing spawned, since only
  spawning raises the count), so a system not simulated since its last restart never finishes.
- `requestReadback` copies the particles after the system's next simulated step into a host-visible buffer (a copy
  after the spawn pass), and `takeReadback` returns the live ones (`ParticleSnapshot`, in simulation space and slot
  order) once that frame has finished, which it sees when the system is next simulated in the same frame slot. It is
  for tests and tools: one buffer of `maxParticles` per system, allocated on first use. `particleSimulation` uses it
  to show one seed gives the same particles bit for bit and `advance(0)` changes none. `requestSortReadback` also
  copies the sorted list the first view that sorts the system wrote for that step, or the first among the views a
  `ViewMask` names, in creation order (the sort's copy claims it, `claimSortReadbackBuffer`); `takeSortReadback`
  returns its live slots with the readback (none for an additive system, or when none of those views is rendered and
  draws it that frame). `particleSimulation` reads back
  the lists of two views whose cameras face each other, the second sorted after the first rewrote the list.
- A system submitted after compute was recorded (later in `render()`) is neither simulated nor drawn that frame.
- `maxParticles` stays within 65535 workgroups (`MAX_PARTICLE_CAPACITY`), and `createParticleSystem` and
  `setDescription` also refuse a capacity past the device's `maxStorageBufferRange`, workgroup count or
  `maxMemoryAllocationSize` (`findParticleCapacityProblem`, `std::invalid_argument`), the limit counting the sort
  list as part of it.
- `createSmokeSystem` refuses 0 particles, or more than those limits allow, the same way (`findSmokeCapacityProblem`,
  `SmokeCapacity.h`); its default count fits the smallest limits Vulkan guarantees.

## Release and deferred destruction

- `LogicalDevice` owns a `DeferredDestructionQueue`: resources the GPU may still use (released assets, and uniform
  buffers, lights, clouds, smoke systems and render objects dropped by their owner) are `retire`d to it and destroyed
  once the frame timeline shows the last frame that could use them has finished, so destroying a resource never
  idles the device.
- Device-idle waits remain only for teardown, swapchain rebuilds and `SingleUseCommandBuffer`. One more wait, for the
  frames already submitted rather than the whole device, happens only when an allocation would otherwise fail
  ([Running out of memory](#running-out-of-memory)).
- `AssetManager::release()` takes a render object, model or texture, or a rigged object or model, and retires it at the
  end of a frame once nothing else holds it; its descriptor sets go back to their pool. Render objects, models and
  meshes go sooner when memory runs out between frames (render objects not while `renderObjects` has borrowed any);
  textures never do, as ImGui may draw them in the coming frame.

## Shutdown and application-held resources

- The engine destroys the Vulkan device in its destructor whatever the application still holds, since the getters
  hand out `shared_ptr` copies and every resource handed out holds a device reference or a Vulkan handle. So
  everything that owns Vulkan objects either is destroyed by its owner's shutdown or derives from `DeviceObject`
  (`logicalDevice/DeviceObject.h`).
- A `DeviceObject` registers with its `LogicalDevice` (the newest-first set is the header-only `ShutdownRegistry.h`,
  headless test `shutdownRegistry`) and implements `destroyVulkanObjects()`, which destroys the
  objects it owns (in reverse order of creation; a `PooledMemory` gives its range back) with the device idle.
  `shutdown()` runs that, unregisters and drops the object's device reference. It is idempotent, and the object is
  then inert: dropping it is safe at any time, it never keeps the device alive, and a call that needs the GPU
  (`requireActive`) throws `std::logic_error`. Only plain CPU state getters (transforms, names,
  capabilities) and `AssetManager::release` stay harmless. Getters of descriptor sets and GPU resources must not be
  called after shutdown; `LightingManager::getLightingDescriptorSet` and `UniformBuffer::getDescriptorSet` throw, the
  rest (`DescriptorSet::getDescriptorSet`, `DescriptorSet::updateDescriptorSet`, `UploadQueue::record`)
  read cleared state. Shutdown runs on the frame thread only.
- Every handed-out type is one: textures, `Model`, `Mesh`, `RenderObject`, `Material`, `Cloud`, `SmokeSystem`,
  `ParticleSystem`, `VolumeSurface`, `VolumePalette`, lights, `DescriptorSet`, `UniformBuffer`, the subsystems
  `AssetManager`, `LightingManager`, `RenderingManager`, `UploadQueue`, and the objects `RenderingManager` hands out
  (`Renderer2D`, `Renderer3D`, `MousePicker`, `FrameScheduler`, `Profiler`). `Font` holds only such
  objects. `ImGuiInstance` and `Window` have their own idempotent `shutdown()`.
- The destructor of `VulkanEngine` runs, with the device idle: the `JobPool` workers go first; released assets and
  retired resources are flushed; then `RenderingManager`, `PipelineManager`, the surface, `ComputingManager`,
  `LightingManager`, `AssetManager` and `UploadQueue` shut down; the queue is drained again; `shutdownObjects()` shuts
  down what the application still holds, newest first, while ImGui still exists (textures remove their ImGui descriptor
  sets); then `ImGuiInstance`, `Window` and `LogicalDevice::shutdown()` (drain, device memory freed, device
  destroyed). A debug build asserts that the device has no other owner left and no memory range is still held.
- After `LogicalDevice::shutdown()` retiring a resource is an error (asserted): everything a retired resource holds
  would have to be destroyed with a device that is gone. A new class that owns Vulkan objects and can be held by the
  application derives from `DeviceObject`; one that only a subsystem owns is reset by that subsystem's shutdown.
- A resource's destructor retires or releases through `m_logicalDevice` only when it is still set.
- Not covered: Vulkan objects an application creates itself, and what a `getXxx()` hands out beyond the types above.

## Descriptor allocation

- Sets for assets come from a `DescriptorAllocator` (pools created with `eFreeDescriptorSet`, a new one only when none
  has room, emptied pools reused).
- A `DescriptorSet` built from it hands its sets back through the deferred-destruction queue, so a frame in flight can
  still bind them, and a render object dropped without `release` is safe too.
- Pools of engine-lifetime owners (renderer, lighting, pipelines) are plain pools.

## Levels of detail

- How they are chosen and drawn is in [rendering.md](rendering.md#levels-of-detail). `generateModelLods`
  (`objects/ModelLod.h`, engine independent, headless test `modelLod`) makes them with meshoptimizer: one index list
  for all of them over the model's own vertices, with each level's range and error, as plain data that the
  [derived data cache](#derived-data-cache) stores. The GPU may hold only the coarser ones
  ([Geometry residency](#geometry-residency)).
  Each level is simplified from the one before to half its triangles, and the last is the one after which too few
  triangles go (`maxKeptShare`), which a limit on a step's error of a tenth of the model's size also causes, or the
  first below `s_minModelLodTriangles`.
- The simplifier weighs the normals and texture coordinates with the positions, so shading and textures keep their
  place. It never moves a vertex, and an open border may shrink within the error. It joins vertices only where their
  positions are bit-identical, so positions that differ by rounding, such as the two sides of a texture seam, are made
  equal first (`snapPositions`, `objects/VertexSnap.h`), or each side would be simplified on its own and leave cracks.
- A skin that is simplified for its rest alone comes apart where it bends: what is flat there, as along a limb, looks
  like nothing to keep. So it is simplified for a few poses too (`LodPoses`, `makeSkinLodPoses`), with every joint
  turned about one axis and a third of the shape keys on in each, with and without smoothing. The places in them are
  attributes, weighed to count as distances, and so are in the error. They are part of the cache's key.
- `ModelLodBuilder`, owned by `AssetManager`, makes them on the `JobPool` at the lowest priority, behind the chunks of
  a [volume surface](volume-surfaces.md#order) still filling in, and on half of the workers at most, since a job that
  runs does not make way for others. A job shares ownership of the model's immutable `ModelGeometry` and knows neither
  the model nor the engine; the builder holds models weakly, so releasing one drops its levels wherever they are. The last
  step of a job may let go of the geometry ([the CPU's copy](#the-cpus-copy)). Jobs
  in flight are bounded in number and in triangles, and further models wait as weak pointers. They start with the frame
  after a model was created, not during a load, which they would slow down.
- Results come back through a `CompletionQueue` once a frame (`AssetManager::updateLevels`). The indices go into
  one buffer of the model (`Model::uploadLods`) through the `UploadQueue`, in parts no larger than its bytes per frame
  leave room for after what the frame's volume meshes took (`nextUploadPart`, `UploadSchedule.h`): the levels of 4
  million triangles are 48 MB, whose staging buffer and copy would stall one frame. Only the last part completes the
  upload (`UploadRequest::completes`), and all levels are drawn from the frame after it was submitted. A model released
  between parts takes the rest with it. Memory is asked for with `MemoryRecovery::none`: without it for the buffer or a
  part's staging, what was made is retired and the model stays at level 0.
- A job first looks for the levels in the cache (`loadModelLods`, `objects/ModelLodCache.h`), and stores what it made.
- `VulkanEngine` cancels the builder before it destroys the `JobPool`, whose destructor waits for the running jobs. The
  token is read before each level, as the simplifier cannot be interrupted, so closing during the first level of a
  model of millions of triangles waits a few seconds.
- Measured on one core of a desktop CPU: about 0.6 s for 500,000 triangles and 20 ms for 20,000. The levels' indices
  take about as much memory as the model's own.

## Textures and their mip levels

A `Texture2D` has a full mip chain, of which the GPU holds the coarsest levels: all of them, unless something asked for
fewer. The engine itself asks for what is drawn, within the memory budget ([Texture residency](#texture-residency)).

### Making the levels

- `loadMipChain` (`textures/MipChain.h`, engine-independent, headless test `mipChain`) decodes the image and makes every
  level on the CPU, each from the one before. It is the one place a texture's texels come from, for the first load and
  later ones, given a `TextureSource`: the file's path, and the [derived data cache](#derived-data-cache) if there is
  one. So nothing is kept in memory once it is on the GPU.
- Level sizes are Vulkan's, halved and rounded down. A level is an area average, so an odd size weighs three texels
  instead of dropping one, and an image of one row or column is halved along the other.
- A color texture in the linear [lighting space](rendering.md#lighting-space) has an sRGB format and is averaged in
  linear light (`MipEncoding::srgb`, `Texture2D::getEncoding`). In the `display` space it is UNORM and averaged as
  stored. A data texture (`TextureContent::data`, `MipEncoding::data`) is UNORM in both, every channel averaged alone.
- The color of color textures is weighed by alpha, so what clear texels hold does not darken a cutout's edges, unless
  the whole image has one alpha. Alpha is averaged as it is, so coverage is what plain averaging gives. How a texture
  will be used is not known when it is loaded, so this also applies to an image with varying alpha that is drawn opaque
  or whose alpha means something else (`AssetManager::loadTexture` says so).
- The levels can be [compressed](#texture-compression) after that, each from its own texels.
- One core of a desktop CPU takes about 6 ms for 2048 x 2048 and 25 ms for 4096 x 4096, and about twice that with
  varying alpha: a fraction of decoding the file. sRGB takes about six times as long. A blocking load shares that with
  the `JobPool`'s free workers (`parallelFor`), which brings 4096 x 4096 to about 6 ms.

### Resident levels

- The image has exactly the resident levels, and its level 0 is the finest of them. So a sampler can reach no other, no
  shader or draw knows of it, and what is not resident takes no memory. Changing the levels makes another image: the
  levels both have are copied on the GPU, finer ones come from staging, and once everything is in it the texture takes
  the new image and retires the old one. During a change both exist.
- A texture that goes retires its image too, however it went: a change that has just ended or was broken off left
  commands in flight that a frame count since its last draw does not show. One released through `AssetManager` waits for
  the frames in flight twice that way: the texture first, then its image.
- The alternatives do not fit: a sampler's `minLod` or a view of some levels leaves the memory bound, and sparse
  residency is optional, frees whole pages only, keeps the tail bound and needs a queue operation for each change that
  the frame would have to wait for.
- The floor (`getFloorMipLevels`), the levels of at most 64 texels a side, which are all of a texture that small, is
  always resident.
- Loading goes through the same steps as a change (`beginChange`, parts, `finishChange`), but waits for each part of at
  most 32 MiB. `TextureResidency::floor` loads only the floor.
- `AssetManager::setResidentMips` asks for a number of levels, counted from the coarsest, and returns at once, as
  [Texture residency](#texture-residency) does by itself. `TextureStreamer`, owned by `AssetManager`, carries requests
  out once per frame, before anything is recorded. Its rules are in `MipStreaming.h` (headless test `mipChain`):
  - Fewer levels need no data: the change is recorded in the same frame, unless uploads wait before it, and shown in the
    next. The new image exists beside the old one until the GPU is done with that, so changes to fewer levels wait for
    one another past 64 MiB of new images, or one larger image.
  - More are read again on the `JobPool`, behind the chunks of volume surfaces and before levels of detail, on half of
    the workers, while no more than 256 MiB of decoded images exist anywhere, or one larger image. Then they go through
    the `UploadQueue`, coarsest first, in parts of whole rows no larger than its bytes per frame leave room for
    (`MipUploadCursor` in `UploadSchedule.h`, headless test `uploadSchedule`). A worker frees the decoded image, which
    takes milliseconds.
  - A new request changes the one under way. A file that was decoded has every level, so it serves any request for more
    than are resident. Read from the cache, it has the levels that were asked for when the job started: what it has
    goes up first, and another job reads the rest. An image being filled is finished first when it is on the way to
    what is asked for now (`isOnTheWay`), and else started over, so requests that change every frame still get
    somewhere.
  - A request for more levels fails for good when the file cannot be read or has another size, or there is no memory for
    the image or a part (`MemoryRecovery::none`): the texture stays as it was. One for fewer levels gives memory back, so
    without memory for its image it waits and tries again (`MemoryRetry`).
  - `Texture2D::getResidentMipsStatus` says how the last request stands, and why it failed. It is the texture's own
    state, so asking it of every texture each frame costs a read each.
  - Cancelled work ends before the next level; a decode that runs is finished first.
  - With no change under way it costs nothing.
- `FrameStatistics::memory` has the texels resident, how much of them is compressed, and those of all chains.

### Texture compression

`EngineConfig::Assets::textureCompression` is `none` by default, which changes nothing: textures are RGBA8. With `fast`
the textures of `loadTexture` are kept in block compressed formats, an eighth of the size without alpha and a quarter
with it, on the GPU and in the derived data cache.

- **Formats** (`MipFormat.h`, headless test `blockCompression`). A texture whose every texel has alpha 255 is BC1, any
  other BC3. BC1 could hold an alpha of one bit, but that would harden the edges of cutouts and lose the color of clear
  texels. The file decides, not the use, which is unknown when it is loaded. Formats are sRGB or UNORM by the texture's
  `MipEncoding` (`vulkanFormat`, `MipVulkanFormat.h`).
- **What is not compressed.** Images of less than 64 KiB with their levels, which gain nothing in blocks of device
  memory; levels that compression would make less than 32 KiB smaller, such as the floor of a texture nothing draws,
  which is compressed with the levels it gains later; volume palettes, whose arrays scale and mix textures of any size
  ([their own way](volume-surfaces.md#materials) of reading a compressed one); the leaves of the foliage, fonts, ImGui's
  own textures, cube maps, 3D textures and whatever the engine writes or reads back; data textures
  (`TextureContent::data`), whose directions or numbers would show the errors of BC1 more. Normals need BC5 with shaders
  that make up its third coordinate. A gray map loaded as a color is compressed, and endpoints of 5, 6 and 5 bits can
  tint it slightly.
- **Encoder.** `compressMips` (`BlockCompression.h`, the one translation unit with stb_dxt) compresses each level from
  its own RGBA texels. A block over the edge of a level, as in one of an odd size or of less than 4 texels, repeats the
  last row and column. It uses stb_dxt's normal mode: the high quality one gains 0.15 to 0.25 dB on the repository's
  textures and takes 5 to 30% longer (`blockCompression --time PATH...` prints both). Normal reaches 36 to 40 dB on
  photographic textures at about 50 million texels a second for each core, so one of 4096 x 4096 takes about 0.4 s,
  which the `JobPool`'s free workers share.
- **Nothing waits for it.** What the cache has is loaded compressed. Anything else is loaded uncompressed and drawn at
  once, and `ResidencyManager` has it converted: a job reads the source again, compresses it and stores it, and the
  texture takes the new image as it does for other [levels](#resident-levels), which ImGui ids and descriptor sets
  follow. The levels are decoded a second time for that, since keeping them would take several times the memory of the
  result until the last texture is done. Conversions are read after everything that lacks levels, and about 64 MiB of
  them are under way at once.
- **Loading within the budget.** Uncompressed levels are temporary, so while residency is on they get no more than half
  of the memory budget (`residencyInterimBytes`); without it textures load whole. Past that half, a texture starts with
  few levels, and its finer ones arrive compressed. So a scene that fits only compressed loads without passing the
  budget, and looks coarse for the first seconds of the first run. Its later runs find it in the cache.
- **Levels.** One that gains levels before it was converted gets all of them compressed. One that loses levels is copied
  as it is, since memory is wanted back at once, and converted later. The planner counts each texture with what it has
  now and with what it takes once converted (`ResidencySample::residentTimes`), so goals are set by the final size.
- **Past the budget** converting comes before taking levels away, as it takes nothing that shows. The planner takes what
  conversions will give back off what is in use, and only sheds the rest. A conversion needs room for the compressed
  levels beside the uncompressed ones, no more than losing one level does. So it may start where nothing else fits:
  alone, or past the budget for up to 64 MiB at a time while nothing shows with levels missing. If the device refuses
  even that, levels go first and it asks again at once.
- **When it fails**, because the file is gone or there is no memory, the texture stays uncompressed and complete, and
  asks again as one that lacks levels does, also while residency is off. Until it succeeds it counts with what it takes
  uncompressed, so it loses levels if memory is short. A file that lost its opaqueness since it was loaded counts as
  failed.
- **Without device support** (`GpuCapabilities::textureCompression`: the feature `textureCompressionBC` and sampling,
  linear filtering and copies of the formats) everything stays RGBA8 and `AssetManager::getTextureCompression` returns
  `none`. Desktop devices have it, mobile ones often do not.
- `FrameStatistics::memory.textureCompressedBytes` has what is compressed, `residency.awaitingCompression` how many are
  still to be, and `getTextureResidency` whether a texture is. `objectLoading --check-compression` checks all of this on
  a device, and that each level there has the bytes the CPU makes of the file (`AssetManager::readTexture`).

### Texture residency

`ResidencyManager` (`assets/residency/`), owned by `AssetManager`, decides how many levels each `Texture2D` has, and
which levels of detail each `Model` ([Geometry residency](#geometry-residency)), under one budget.
Applications do nothing for it, and nothing is lost while memory is comfortable: a texture loads whole and stays whole.
Only near the [budget](#the-budget) does it take levels away that no draw shows, and it adds them again when one does.

**Demand** (`utilities/TextureDemand.h`, `UvDensity.h`) is the least distance in texture coordinates between
neighboring pixels, over all uses of a texture in a frame:

- `coords per pixel = world size of a pixel * UV density / object scale * texture scale`. The world size is
  `allowedLodErrorSquared` of the nearest point of the object's bounds to each view it is drawn in, at the view's
  corner, where pixels are closest together. The UV density is measured once when a `Model` is made: how far the
  coordinates move along the direction the most stretched triangle stretches the texture most. That is the axis an
  anisotropic sampler goes by, so grazing angles need no term of their own. The level follows from it and the texture's
  shorter side.
- A triangle that shows less than 1/4096 of the texture across, as rounded corners make many in real models, counts by
  the detail along that line, and one that shows a single point needs the coarsest level only: a model that takes its
  colors from single texels of a texture with finer cells than the floor has should be pinned. 0.1% of the area may be
  one level short of what it shows.
- Each assumption errs toward the sharper level, by one or two levels for a typical model: a texture one level below
  its demand usually looks the same. The `textureResidency` headless test compares the formula with what an anisotropic
  sampler picks for random planes.
- `Renderer3D` notes it on `Texture::getDemand()` after it writes the object table, and not at all in frames where the
  manager has nothing to decide (`beginDemand`). What a slot's demand takes from its object alone is kept with the slot
  and computed with it (`SlotDemand.h`), so the walk reads arrays only, on the `JobPool`'s free workers and the frame
  thread. The frame thread then notes each run of slots that share a material once, with the run's least distance.
  Both textures of a run are noted at its end, so the two may reach the planner's list in the other order.
- What the application does not draw demands nothing. One that culls objects itself has their textures fall to the floor
  when memory is short, and should pin or preload those that come into view at once.
- A model whose bounds contain the camera, such as a landscape in one piece, counts as at no distance from it, so its
  textures are demanded whole.
- By distance only, in whatever direction the object is, so that turning the camera and rays that leave the view find
  what they need: a ray's way is at least as long as the straight line. `seen`, which decides who gives way first, is
  whether the bounds are in a view, or true for all objects in a frame that traces rays.
- Shadow maps sample only the textures of cutouts, which therefore count for every view. Outlines sample them alike.

Always demanded whole: textures shown through ImGui (`getImGuiTexture`), the sprites of particle systems, objects whose
pipeline displaces or magnifies what it draws (`showsTexturesUnscaled`) and models whose texture coordinates are not
finite. A new use of a texture outside the object table must note its demand, or `noteWhole`. The foliage's leaf
texture, fonts, cube maps, 3D textures and texture arrays are not managed.

**The policy** is `ResidencyPlanner` with the rules and numbers of `ResidencyPolicy.h`: engine-independent, simulated by
the headless tests `textureResidency` and `modelResidency`, and knowing assets by index and size only. What it says of
textures below holds for models too.

- Above 90% of the budget it takes levels away until use is below 80%; it adds levels up to 85%.
- The goal of a texture is one level more than demanded, or the floor for what nothing draws. Where all goals do not
  fit, every texture goes without the same number of levels (`withheldLevels`), and what no view shows without one
  more, so the lack is spread. Room left over gives single textures a level back.
- Levels go first from the texture with the most to spare, and among equals from the one needed the longest ago. They
  come first to what a view shows, then to the texture that lacks the most. One that lacks several gets all but the last
  first, as the last is most of the bytes.
- Against changing to and fro: a demand counts for 60 frames after it is gone, a texture keeps what it gained for 120
  frames, and the number of withheld levels falls at most every 120, then as far as fits below 80%. It never rises
  past what leaves every texture at its floor. So after a short squeeze all is back within about 120 frames and the time
  the uploads take.
- While all levels of everything loaded fit below 85%, nothing can be withheld, and what each number of withheld levels
  would take is not added up.
- Per frame it looks at 64 textures, or 256 while some lack levels or memory is short, and every 16th frame only while
  all is well. A draw that asks for more than the planner knew puts its texture on a list (`DemandAlerts`), which costs
  the draw a comparison, and up to 256 of those are looked at in the next frame. With memory to spare, levels are asked
  for in the frame that finds them lacking; when it is short, once all textures were seen, so that they share.
- At most 128 changes are under way, with 128 MiB to add, half of that for what no view shows, and as much again for
  levels of up to 4 MiB, so that small textures do not wait for large ones.
- While a texture changes its old and its new image exist, and the old one goes some frames after. So the planner counts
  what each texture holds, what it has allocated beside that and what is still to go, all by its whole mip chain
  whatever limit it has. The rest of use is someone else's. Levels are added when use will be below 85% once all has
  settled, and when the new image fits in the budget beside everything until then.
- Free space in the shared [blocks](#device-memory) of 2D textures counts as in use for the driver, but only these
  textures can use it, so it is not someone else's either: up to a tenth of the budget of it does not count
  (`residencyUsedBytes`), which keeps use itself within the budget.
- Above the high mark, idle blocks of device memory are given back too, every 60 frames at most, and less often, down to
  every 960, while there are none.
- A texture that got no memory asks again after 60 frames, then after twice as many each time, up to 3840. One whose
  file cannot be read asks again after 960, as a file can be locked for a moment, and only counts with what it has. It
  still gives levels up, which takes no file. A model needs its source for that too: one that has lost it counts with
  all it holds, and the others make up for it, so that use stays below 90%. `unpinTexture`, `pinTexture` and `setResidentMips` let either try at once.
- A frame that draws no objects, such as a minimized window's, decides nothing: demand is unknown then, not zero.
- A texture loaded when memory is short starts with the levels that fit up to 90%, or in a sixteenth of what is left of
  the budget, so that a scene too large for the budget still loads. Only the floors, which are always loaded, can pass
  the budget then.

**Loading order.** Textures loaded first take what is there, so what comes after them makes them give way before any
frame does. `loadModel` and `createModel` end with `relieve`: above 90% of the budget textures and models lose levels
until use is below 80%. An allocation that the driver refuses between frames takes them too, as far as it needs. Both
withhold the same number of levels from all (`ResidencyPlanner::reclaim`), and what nothing has drawn yet counts as
needed as it was loaded. Each texture is copied to its smaller image on the GPU, waited for, and its old image
destroyed before the next is done, so this takes little memory besides. The following frames give back what draws need.
What still depends on the order:

- Meshes, volume surfaces, fonts and render targets do not relieve: textures give way for them in the next frames, or
  when an allocation is refused. While a frame is recorded nothing gives way for one.
- One load passes the budget while it lasts if it is larger than the tenth that is left.
- Textures that are pinned, the application's (`setResidentMips`) or given to ImGui give nothing, nor does any when
  residency is off.
- Until they are drawn, textures loaded late have fewer levels than those loaded before.

**The application** can, but never has to, say more:

- `preloadTexture` loads levels before anything draws them and returns false, changing nothing, when they do not fit.
  They count as drawn in a view for 600 frames, also when they were there already or draws need more of them at first.
- `pinTexture` keeps a texture's levels whatever else needs the memory. `setResidentMips` takes it over altogether: the
  manager then leaves it alone. `unpinTexture` ends either.
- `getTextureResidency` says what a texture has, what it is demanded with, who decides and its bytes.
- `EngineConfig::Assets::Residency::enabled` or `setTextureResidencyEnabled` turns it off: textures keep all they have.
- `maxTextureDimension` or `setMaxTextureDimension` limits the largest side of a level, for loads too. The derived data
  cache still keeps the whole chain, so the limit is not part of its key, changing it needs no new entry, and a load that
  finds one reads only the levels within the limit. Without an entry the image is decoded and stored whole. Only textures
  of `loadTexture` are limited, not the palettes of volume surfaces or the leaves of the foliage.

The defaults are the same on every device. For one without device memory of its own, where a budget is part of the
system's memory and bandwidth is short, `maxTextureDimension = 2048`, or 1024 on a display of 1080 lines or fewer, is
recommended, and [`textureCompression = fast`](#texture-compression), which also saves bandwidth: with both a texture of
4096 x 4096 takes 2.7 MiB at 2048, or 0.7 at 1024, instead of 85. `FrameStatistics::residency` has the changes, the
textures below their demand and the levels withheld.

### Descriptors of a texture

`Texture::getImageVersion` changes with the image. A set of the frame slot being recorded is no longer in use, so each
holder of a descriptor writes that slot's again when its version is old, and the retired image outlives the others:

- `Material`: a texture knows its materials, and `AssetManager::updateLevels` refreshes theirs in the first frame of each
  slot after its image was replaced. It looks at no other, as going over thousands takes a third of a millisecond.
- The ray tracer's texture array is written every frame.
- `ParticleSystem` compares when it prepares a slot, `FoliagePipeline` before the frame's first draw.
- ImGui: an id (`getImGuiTexture`) is for the frame being built, and the application asks for it each frame. The set
  behind it is retired with the image it shows, and the next call makes one for the new image, so nothing piles up in
  ImGui's descriptor pool ([imgui-and-windows.md](imgui-and-windows.md#textures-in-imgui-windows)).
- A volume palette copies its textures, levels included, when it is built (`Texture2DArray`). One without all of its
  levels is read from its file again, straight into its layers and one texture at a time, so a palette needs no more
  device memory for it than its arrays and, where the texture is smaller than those, its finest level.

Font atlases, cube maps, 3D textures and texture arrays always hold all they have.

## Geometry residency

The GPU holds the levels of detail of a `Model` from one on: all of them unless memory is short, else without the finest.
It is [Texture residency](#texture-residency) for models, with the same planner, marks, waits and override functions
(`preloadModel`, `pinModel`, `unpinModel`, `getModelResidency`), and with memory to spare nothing differs from not
having it.

**What is in memory** (`ModelBuffers`, `objects/ModelLevels.h`, headless test `modelResidency`). A model as loaded has
its own vertices and indices, the levels' indices in a buffer beside them and a BLAS of the model itself. One with fewer
levels has one set of smaller buffers: the vertices its finest resident level uses, the indices of that level and of all
coarser ones, coarsest first, and a BLAS of that level. `packModel` numbers the vertices so that each level uses the
first so many, which makes what level k needs a beginning of what level k - 1 needs.

- A change makes a new set and shows it whole, so every draw, ray and pick of a frame meets one state, and the old set
  is retired. Vertex buffers of single levels, bound as needed, would save that copy but take more memory in the usual
  case, all resident, and give hit shaders and the BLAS several buffers per model.
- The triangles of a level are the same ones in the same order wherever they are drawn from.
- `ModelStreamer` carries changes out as `TextureStreamer` does: read on the `JobPool`, uploaded in parts, the BLAS built
  with the last part and compacted some frames later, for at most 250,000 triangles a frame or one larger model. All of
  its device memory is allocated before the first part, the uncompacted BLAS and the build's scratch included, so one
  that lacks memory uploads nothing in vain, and the planner counts all of that until it goes. Fewer levels wait for
  memory longer after each failure until one change is through (`ModelStreaming.h`). The model shows what it had until then. One that goes retires the buffers a change made, as frames in flight may still write
  them. Fewer levels need reading as well, as the larger set is not in that order.
- The buffers of models are in memory blocks of their own, grouped by size like those of textures.

**The levels that never leave** are those of fewer than 2048 triangles, and always the coarsest (`floorLevel`). A model
without coarser levels is not managed.

**Demand** is the finest level any object of the model was given by `Renderer3D::selectLevels`, noted on
`Model::getDemand` (`utilities/GeometryDemand.h`). The levels are chosen on workers and noted afterwards by the frame
thread, once per run of slots of one model (`foldLevelDemands`, `SlotLevels.h`). Picking asks for nothing: it takes
the model itself, or the finest level there is ([mouse-picking.md](mouse-picking.md)). `seen` is as for textures, so
while rays are traced nothing gives way for being out of view. What is asked for and not there is drawn at the finest
level there is, by every pass (`drawnLevel`), and counted in `ResidencyStatistics::coarserObjects`.

**In the policy** models go without one level fewer than textures from the second withheld on: half the triangles show
more than a texture's next level.

**Off** with the levels of detail (`Renderer3D::setLevelOfDetail` with a pixel error of 0): every model is then needed
whole and none loses anything. `setTextureResidencyEnabled` is for both.

**The limit.** `finestModelLod` (`EngineConfig::Assets::Residency`, `AssetManager::setFinestModelLod`) keeps finer levels
out of device memory altogether, for hardware with little of it. `loadModel` then makes the levels before it returns, or
reads them, which takes as long as [Levels of detail](#levels-of-detail) says without a cache entry.
`LevelOfDetail::finestLevel` is the one that only draws coarser.

**Loading.** A model gets the finest level whose buffers and compacted BLAS fit as a texture's would, and whose
uncompacted BLAS and scratch fit in what is left of the budget besides. Render targets and shadow maps are created with
the first frames, some hundred MiB that loading before them does not know of: a scene that fills the budget passes it for
some frames then, until levels gave way.

### The CPU's copy

A model from a file drops its vertices and indices once its levels are known and the
[derived data cache](#derived-data-cache) has written the packed geometry, which changes are then read from. The write
happens some time after the levels are made, and may never: a `CacheReceipt` says which, and until it says stored
everything stays (`ModelSource`, `ModelLodBuilder`). When the entry is gone later the file is imported again and stored
again, and refused when it holds another model by now. A part of a rigged model file (`ModelFile::rigBone`) is read
again as its bone's part, not as the whole file. An entry that is evicted or cleared once the disk is full therefore
costs an import for each change. The copy stays

- without a cache, for a model the cache dropped (`CacheStatistics::entriesDropped`), and for models of fewer than 2048
  triangles, whose levels would take importing the file each time;
- for `createModel`, which has no file: the triangles stay, the levels' indices until the cache has them;
- without levels of detail, as nothing is read again then;
- with `EngineConfig::Assets::Residency::keepModelGeometry`;
- once `getGeometry`, `getVertices` or `getIndices` was called. The first call reads what was dropped again, from the
  cache in the model's own order or else from the file, and keeps it for good, as the application may hold references.
  They are safe on any thread. The caller pays: calling one right after loading, which is free, or the setting above
  avoids that. Only the reading call and others that ask meanwhile wait for it, never the frame thread's own work.

The file's path is made absolute when it is loaded, so the application may change its working directory.

## Derived data cache

`DerivedDataCache` (`assets/cache/`) keeps what is made from assets as files: the mip levels of 2D textures
(`textures/MipCache.h`), the levels of detail of models (`objects/ModelLodCache.h`) and models packed for
[streaming](#geometry-residency) (`objects/PackedModelCache.h`). It changes how long things take, never what they are:
the levels read are the bytes that would be made. Everything about it is engine independent and covered by the headless
test `derivedDataCache` (`--time` prints what its steps cost).

- **Where.** `EngineConfig::assets.cache` turns it off or names the directory. By default it is
  `VulkanEngine/DerivedData/<executable>` in `%LOCALAPPDATA%`, in `$XDG_CACHE_HOME` or `~/.cache`, or in
  `~/Library/Caches` (`CacheDirectory.h`). The executable's name keeps applications apart, since `maxBytes` holds for a
  directory: with a shared one, the application with the smallest limit would delete the others' files. It does not
  change with where or in which version the application is installed; those with the same name do share. The files stay
  after an uninstall and hold the content of images, though their names are hashes, so a shipped application should name
  a directory of its own. Directories the engine creates are for their owner only (0700, on Windows what the user's own
  give). Any of the files can be deleted at any time.
- **It never makes anything fail.** A directory that cannot be created means no cache. After the first write that fails
  (a full disk, a directory that is read only) nothing more is stored in that run, and reading goes on. Either says so
  in one line of the log. A damaged or foreign file counts as none, and is replaced; so does an entry that is whole but
  not what the texture or model needs, another size included, and one there is no memory for. What is not a regular file
  is never waited for (`RegularFile`).
- **Keys.** An entry's name says what it is of and its stamp which state of that, so a changed asset replaces its own
  entry instead of leaving one behind.
  - A texture's name is the path the system finds its file by, links resolved, and `MipEncoding`, so no spelling of a
    path has another file's entry. That of its [compressed](#texture-compression) levels has the compression too, so
    both can be stored, and turning it on or off finds what is there. Its stamp is the file's size, its time of last
    change, a hash of 4 KiB at its start, middle and end, and `s_mipChainVersion`, with `s_blockCompressionVersion` for
    compressed ones. The samples are for uncompressed images, whose size says nothing, and for installers and copies
    that give files a fixed time. What is not noticed is a change between the samples that keeps the size *and* the
    time: touch the file after one, or clear the cache. Hashing all of the file would notice it, but takes as long as
    reading the levels does. The stamp is taken before the file is decoded and again after, and nothing is stored when
    it changed.
  - A model's name is a hash of the positions, normals, texture coordinates and indices, which are in memory anyway: 1.5
    ms for 500,000 triangles, whose levels take 0.7 s to make. So models from files and `createModel` are stored alike,
    and equal ones once. Its stamp is `modelLodVersion`: the simplifier's version, every constant and option that
    decides what is made, the snapping's included, and a version of the steps. The packed model has the same name.
  - **Change `s_mipChainVersion` (`MipChain.h`) or `algorithmVersion` (`ModelLod.cpp`) with anything that changes what
    is made**, stb_image included, and `s_blockCompressionVersion` (`BlockCompression.h`) with the encoder or its
    settings. The `mipChain` check fails when the levels of an image are others than before; those of models are made in
    floating point, which compilers do differently, so nothing checks them.
- **What is not stored.** Images of less than 64 KiB with their levels, and models of fewer than 2048 triangles: finding
  a file takes about as long as making those. Also not cube maps, 3D textures, fonts and volume chunks.
- **Format** (`CacheFile.h`). A header with a magic number, version, the key, four numbers for the kind and a table of
  sections with a hash (XXH64, `utilities/Hash64.h`) each, itself hashed; then the sections. Integers are little endian.
  Every size is held to the file's before anything is allocated, and the readers above it check that the sections are
  levels of this texture or model, down to the range of each index. A model's indices get memory only once its levels
  add up to them, which bounds them by the model's own. A mip chain's sections are its levels, coarsest
  first, so the levels a texture lacks are one read, and only they are read and hashed. A packed model's are the
  vertices and indices each level adds, so coarse ones are read without the finer, and then the number each vertex had
  in the model, to give that back as it was. A mip chain's format number says how its texels are compressed, and one
  that is not what the compression asked for makes counts as damaged.
- **Writing** goes to a temporary file beside the entry, which takes its place in one step. So several engines share a
  directory: a reader finds the old entry or the new one, and of two writers the last one stays. Data is not forced to
  the disk, since the hashes find what a power failure left out.
- **Threads.** Entries are read where they are needed: a worker, or the frame thread in a blocking load. Everything else
  is one job at a time at the lowest priority. Entries wait in memory to be written, sharing the texels with the upload,
  up to 512 MiB or one larger entry; past that they are dropped (`CacheStatistics::entriesDropped`) and stored when they
  are loaded another time. Who writes can ask for a `CacheReceipt`, which says stored or dropped once that is known. `AssetManager::cancelJobs` cancels it before the `JobPool` goes: what waits is dropped, and a
  write that runs ends within 4 MiB.
- **Size.** Past `maxBytes` the entries unused for longest are deleted until a tenth is free. A use is the file's time of
  last change, which a job sets after a hit. The directory is listed once at startup and again when what was written
  since makes it too large, never for a load. Several engines that write at once each count only their own, so together
  they can pass the limit until the next listing.
- **Room on the disk.** An entry is dropped when writing it would leave less than a twentieth of the disk free, held to
  between 1 and 16 GiB (`reservedDiskBytes`): files that can be made again must not be what fills a user's disk.
- **Clearing.** `AssetManager::clearCache` deletes the cache's files, and no others in the directory, in one of its jobs.
  Nothing stored before is found from the call on, and what waits to be written is dropped. An entry that another
  process, or on Windows a load of this one, reads at that moment may stay.
- `AssetManager::getCacheStatistics` has hits, misses and bytes.
- Measured on a desktop with the files in the system's cache: 44 textures of 4096 x 4096 load in 1.6 s instead of 3.0 s
  from uncompressed files, 64 PNGs of 1024 x 1024 in 0.19 s instead of 1.1 s, and the levels of 64 models of 500,000
  triangles are ready after 0.3 s instead of 8 to 10 s. Reading 85 MiB takes about 31 ms, of which 6 ms are the hash.

## Mesh and the upload queue

- `Mesh` (`AssetManager::createMesh`, `release(std::shared_ptr<Mesh>)`) is the non-blocking alternative to `Model`:
  an arbitrary vertex format (`MeshCreateInfo`: bytes, stride, position offset, triangle indices, optional BLAS), no
  CPU copy kept. `Model` keeps the synchronous path (CPU arrays, BLAS built and waited for at creation).
- Creation allocates device-local buffers and enqueues one request on the
  `UploadQueue` (owned by `VulkanEngine`, created before `AssetManager`, frame thread only): a host-visible staging
  buffer filled at creation, the copies, and an optional BLAS build with its scratch buffer. A large upload can be
  several requests of one `UploadState`, of which the last one `completes` it.
- A request can instead write mip levels of a color image (`UploadImage`), from its staging buffer, from another image,
  or both. The first part of an image's upload takes the whole of it from undefined, and the last leaves it ready to be
  sampled. `UploadRecorder` records the copies of any requests; `submitAndWait` is the blocking use of it.
- `RenderingManager` records the queue at the very start of the offscreen command buffer, oldest requests first up to
  `EngineConfig::Rendering::uploadBytesPerFrame` (an upload over the budget goes alone in a frame of its own; ordering
  and budget rules are the header-only `UploadSchedule`, headless test `uploadSchedule`), with one barrier after the
  copies and one after the BLAS builds, and one before the copies when there are images. A request whose owner is
  already gone is dropped.
- What a frame recorded stays pending until `UploadQueue::submitted()`, after the offscreen submission. A frame that is
  abandoned before it leaves the requests, and the next one records them again. Staging and scratch buffers are retired
  through the deferred destruction queue in the frame they were submitted.
- `VulkanEngine::render()` calls `UploadQueue::beginFrame()` after the frame scheduler's, which marks the previous
  frame's meshes ready, so a mesh is ready (`isReady()`) from the frame after its copies were submitted. `Mesh::draw`
  on a mesh that is not ready is skipped, not an error. Frames that skip the offscreen pass record nothing, so
  uploads wait.

## Device memory

Every buffer and image the engine creates is bound to a range of a few large allocations, so the number of
`VkDeviceMemory` objects stays far below `maxMemoryAllocationCount`. ImGui allocates its own.

- `utilities/Buffers` and `utilities/Images` are the low-level VkBuffer/VkImage helpers. `Buffers::createBuffer` and
  `Images::createImage` get the memory from `LogicalDevice::allocateMemory` and hand back a `PooledMemory`, the
  move-only owner of one range (`get()`, `getOffset()`, `getSize()`, `map()`).
- `DeviceMemoryAllocator` (`logicalDevice/`, safe to use from any thread) owns the blocks. Which bytes of a block are
  taken is `MemorySuballocator`'s, and block sizes are the functions beside it: both are free of Vulkan and checked by
  the `memorySuballocator` headless test. A range comes from the smallest free range found that holds it, and
  neighboring free ranges are joined.
- Blocks are shared by requests of one memory type, device-address flag and kind of resource (buffers and linear
  images, or optimal images, which makes `bufferImageGranularity` irrelevant). Optimal images and buffers share only
  within their group (`imageMemoryGroup`, `streamedMemoryGroup`): what the GPU writes, what is loaded and stays, and
  `Texture2D`s below 1 MB, below 4 MB and larger (`ImageConfig::streamed`). When memory is short, those are replaced by
  smaller ones; anything else among them would settle in a hole and keep the whole block.
- The blocks of a kind start at 8 MB and double up to 64 MB, or an eighth of a smaller heap, and never exceed
  `maxMemoryAllocationSize`. Those of `Texture2D`s are of up to 16 MB, or four images, and a whole number of images of
  the size that needed it. So little is left over at their ends, and few textures have to go for a block to be freed.
- A request over half the largest block gets an allocation of its own, freed as soon as it is released. So does an
  image over 16 MB, of which only a few would fit in a block, and one the driver requires alone
  (`VkMemoryDedicatedRequirements`), or prefers alone from 8 MB up: smaller ones share, so that many textures stay below
  the allocation limit on a driver that prefers it for all.
- A block that empties is kept for reuse, one per kind (the largest) and 256 MB in all; others are freed.
- When the driver is out of memory or allocations, every empty block is freed and the allocation tried again, then
  smaller blocks down to the request's own size, and then what
  [Running out of memory](#running-out-of-memory) describes.
- A buffer with `eShaderDeviceAddress` usage is aligned to at least 256 bytes. Its memory requirements do not cover
  what uses of the address need (acceleration structure scratch data up to 256, shader binding tables up to 64,
  instances 16), and only a resource alone at the start of an allocation gets that for free.
- A block is mapped whole, once, when a range of it is first mapped, and stays mapped; `map()` returns the range's
  part of it. So nothing else maps or unmaps engine memory.
- Mapped memory is written, not read: host-visible memory is usually write-combined, which the CPU reads very slowly.
  What the CPU reads back comes from `Buffers::createReadbackBuffer`, which prefers host-cached memory
  (`MemoryTypes.h`, `memoryTypes` check).
- A range that is given back goes to the next request. So a `PooledMemory` is declared before the buffer or image
  bound to it, and both are retired as one item, so the resource is destroyed first and its bytes are reused only
  after the last frame that could use it. Move assignment releases members in declaration order, memory first, so a
  struct that may still hold a resource clears it before being assigned over.
- A range is not zeroed: it holds what was there before.
- `FrameStatistics::memory` reports the bytes held, the bytes allocated and the allocation count.

### The budget

- `effectiveMemoryBudget` (`MemoryBudget.h`) is how much device-local memory the engine should use: the driver's
  budget (`VK_EXT_memory_budget`) less a sixteenth, as other processes can shrink it at any time, or three quarters of
  the heaps on a device that reports none. `EngineConfig::Memory::deviceBudgetBytes` replaces it, up to the driver's
  budget; 0 leaves it automatic.
- `MemoryPressure` compares the process's use with it: `nearBudget` from 90%, `overBudget` past it. Use is the
  driver's figure, or what the engine allocated on a device that reports none.
- The budget is a target, not a limit: an allocation past it is made as long as the driver allows it, and the first
  frame that ends past it prints one warning.
- `LogicalDevice::updateMemoryUsage` asks the driver, which takes about 3 microseconds: at the end of each `render()`,
  before a texture is loaded or preloaded, since how much of it fits depends on what was loaded before, and after a
  model is. `getMemoryUsage` returns the last answer and `getMemoryRoom` what it leaves of the budget, so reading them
  costs nothing. The message of an allocation that fails for good asks too.

### Running out of memory

When the driver still refuses, `LogicalDevice::allocateMemory` gets memory back and tries again before it throws
(`MemoryReclaimer`, checked with a fake device by the `memoryBudget` headless test):

1. It destroys the retired resources whose frames have finished, without waiting.
2. It waits for the frames already submitted, destroys what is retired up to there and tries again.
3. Between frames only, it calls the memory reclaimers (`LogicalDevice::addMemoryReclaimer`) one by one, which retire or
   free what their owner can do without, and does step 2 after each. `AssetManager` registers one for the render objects
   (rigged ones too), models and meshes released since the last frame, so an application can release a scene and load
   the next without a frame in between, and then one that takes [levels from textures and models](#texture-residency).
   The released render objects stay while the renderer's list names objects it has borrowed
   ([submitting objects](rendering.md#submitting-objects), `AssetManager::holdReleasedObjects`).
4. Back to step 2 until nothing is left to free.

- The wait is safe while a frame is recorded: it covers only frames submitted in full, which wait for nothing the
  frame being recorded signals. What that frame retired itself stays, since its commands may use it.
  `FrameScheduler` tells the device which frame that is (`setFrameProgress`).
- `retireFromPreviousFrame` is for a resource the frame being recorded has not used and will not, so this can free it
  within the frame. A view's resize uses it when there is no room for the old and the new target together, and so does
  a rebuild of the [static shadow casters](rendering.md#ray-tracing).
- It runs only on the thread that created the engine, since retired resources are not synchronized, and not inside
  itself; an allocation elsewhere fails at once. No allocator lock is held meanwhile.
- The final error keeps the type vulkan-hpp gives the result (`vk::OutOfDeviceMemoryError` and its siblings) and says
  what was asked for, what the engine holds and the budget (`describeMemoryShortage`).
- A caller with something to fall back on asks with `MemoryRecovery::none` (`MemoryRequest`, `Buffers::createBuffer`,
  `ImageConfig`): none of the steps above, no query of the driver, and the same exception types at once. So the storage
  buffers the CPU writes (`MappedStorageBuffer`) fall back from device-local to host memory without waiting for the GPU
  each time one grows, and a view's resize tries the new target beside the old one first.
- Work that can be left out should catch the error (`isOutOfMemory` covers its three types) and go without: the merged
  [static shadow casters](rendering.md#ray-tracing), a [view's images](rendering.md#renderingmanager-and-views),
  [shadow maps](lighting-and-shadows.md#shadow-map-pool), a volume surface's
  [chunks](volume-surfaces.md#mesh-time-budget), which do not ask again. `MemoryRetry` (same headless test) says when
  to ask again: after a wait in frames that doubles with each failure in a row, and only with room in the budget for a
  quarter more than what failed, where that is known. A later attempt asks with `MemoryRecovery::none`, since what was
  retired has been freed by then.
