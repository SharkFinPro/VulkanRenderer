# AGENTS.md - Assets

Agents load this file when they read a file in `source/components/assets/`. It holds what a change here must keep.
The full notes are in [docs/architecture/resources.md](../../../docs/architecture/resources.md). Volume surfaces
(`volume/`) have their own `AGENTS.md`.

- A resource a frame in flight may still use is never destroyed directly: `AssetManager::release()` or the owner
  dropping it retires it to `LogicalDevice`'s deferred destruction queue.
- Asset descriptor sets come from the `DescriptorAllocator` and go back through the deferred destruction queue.
  Plain descriptor pools are only for engine-lifetime owners (renderer, lighting, pipelines).
- A `RenderObject` has no uniform buffer or descriptor set of its own; per-object data lives in the renderer's object
  table. Materials are shared per (texture, specular map) pair and held weakly by `AssetManager`.
- A `RenderObject` setter that changes what is drawn assigns through `m_revision` (after its validation), or the
  renderer goes on drawing the old state: the assignment is what marks the object's slot (`MarkedRevision`).
- A `RiggedObject`'s parts are `RenderObject`s the application never sees: a new surface setter of `RenderObject` gets
  one in `RiggedObject`, and whatever hands an object to the application gives the rig in place of a part.
- `RenderObject` and `VolumeSurface` carry a `TransformHistory` the renderer writes while it records (the matrices of
  the last two frames, for the velocity buffer). It is renderer state, not the application's: nothing else sets it.
  So are a `RenderObject`'s scrolled distance (`advanceTextureScroll`) and level of detail (`getLodState`).
- `Model`'s `ModelGeometry` never changes after creation: jobs read it on worker threads and share its ownership. It may
  be gone from the CPU, so internal code reads `getBounds`, `getTriangleCount` and the like, never `getGeometry`, which
  reads it again and keeps it. It goes only once a `CacheReceipt` says the cache has it. `m_source` is read by any
  thread, so take a copy with `getSource`. A job never holds a `Model`, and its result reaches one only on the frame
  thread (`ModelLodBuilder::update`). `ModelLod.cpp` and `VertexSnap.cpp` stay free of the engine (`modelLod` check).
- A `Model`'s buffers and BLAS can be replaced between frames by those of fewer or more levels of detail
  (`ModelStreamer`), so keep no buffer, address or index count of one across frames. A new user of a model's triangles
  draws them at `getFinestResidentLevel` or notes its demand (`Model::getDemand`). `ModelLevels`, `ModelSource` and
  `PackedModelCache` stay free of the engine (`modelResidency` check).
- `Model` is the synchronous path (BLAS built and waited for at creation), and rays read its buffers by
  address, so they must stay until the last frame that traces it; `Mesh` is the non-blocking one
  through the upload queue, and `Mesh::draw` on a mesh that is not ready is skipped, not an error.
- Image files are read through `loadImageFile` (`textures/ImageFile.h`) only; it is the one translation unit with the
  stb implementation and must stay free of the engine and the GPU so the `imageFile` check can compile it.
- Texture levels are made by `loadMipChain` (`textures/MipChain.h`) only, on any thread and free of the engine
  (`mipChain` check); a palette copies them, and scales only what is finer than a source. A `Texture2D`'s image has only
  its resident levels, so its size is `getResidentExtent`. It may be compressed, so bytes come from `mipLevelBytes` or
  `mipTailBytes` with its `getFormat`, never from its size alone. `BlockCompression.cpp` alone has the stb_dxt
  implementation (`blockCompression` check).
- What `loadMipChain` or `generateModelLods` returns is kept on disk (`cache/`, `MipCache.h`, `ModelLodCache.h`,
  `PackedModelCache.h`). A
  change to what either makes needs another `s_mipChainVersion`, `s_blockCompressionVersion` or `algorithmVersion`, or
  users keep the old result.
  The cache stays free of the engine (`derivedDataCache` check), and no failure of it may reach a load.
- A texture's image can be replaced between frames. Whatever keeps a descriptor of one compares `getImageVersion` and
  writes its frame slot's set again; the list of them is in the resources note. An id for ImGui is asked for each frame.
- Which levels a texture or model has is decided by `residency/`: `ResidencyPolicy.h` and `ResidencyPlanner` stay free
  of the engine and of both (`textureResidency`, `modelResidency` checks). Whatever samples a texture outside the
  renderer's object table notes its demand (`Texture::getDemand`), or the texture loses levels while it shows.
- `Texture`'s destructor retires its image, view, sampler and ImGui set whatever used them last; keep new ones there.
- Loading a model file goes through `readModelFile` (`objects/ModelFile.h`), over `importModel`
  (`objects/ModelImport.h`). Both run on any thread and must stay free of the engine and the GPU so the `modelImport`
  check can compile them; `Model` only uploads what they return. `RiggedModelFile`, `RigClipReader`, `RigShapes`,
  `RigShapeReader`, `RigSkin`, `RigSkinReader`, `RigSmoothing` and `RigPose` stay free of both too (`riggedModelImport`
  check).
- `objects/RigBones.h` includes only glm and the standard library, nothing of the repository, as applications use it
  without Vulkan's headers (`rigBones` check).
- A glTF file's references are read through `ModelIOSystem` (`objects/`): the written name first, then percent-decoded
  only inside the model's folder. Keep that limit (`modelReferences` check). Names as written are not confined.
- `AssetManager::createModel` validates in-memory vertices and indices and throws `std::invalid_argument`; keep
  input validation at that boundary.
- A class here that owns Vulkan objects derives from `DeviceObject` and destroys them in `destroyVulkanObjects()`, so
  the engine can destroy the device while the application still holds it. Its destructor retires only while
  `m_logicalDevice` is set, and a call that needs the GPU starts with `requireActive`.
- All `AssetManager` calls are on the frame thread, but for the static `readModelFile`.
