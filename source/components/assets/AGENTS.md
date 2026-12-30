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
- `RenderObject` and `VolumeSurface` carry a `TransformHistory` the renderer writes while it records (the matrices of
  the last two frames, for the velocity buffer). It is renderer state, not the application's: nothing else sets it.
  So are a `RenderObject`'s scrolled distance (`advanceTextureScroll`) and level of detail (`getLodState`).
- `Model`'s `ModelGeometry` never changes after creation: level of detail jobs read it on worker threads and share its
  ownership. A job never holds a `Model`, and its result reaches one only on the frame thread
  (`ModelLodBuilder::update`). `ModelLod.cpp` and `VertexSnap.cpp` stay free of the engine (`modelLod` check).
- `Model` is the synchronous path (CPU arrays, BLAS built and waited for at creation), and rays read its buffers by
  address, so they must stay until the last frame that traces it; `Mesh` is the non-blocking one
  through the upload queue, and `Mesh::draw` on a mesh that is not ready is skipped, not an error.
- Image files are read through `loadImageFile` (`textures/ImageFile.h`) only; it is the one translation unit with the
  stb implementation and must stay free of the engine and the GPU so the `imageFile` check can compile it.
- Texture levels are made by `loadMipChain` (`textures/MipChain.h`) only, on any thread and free of the engine
  (`mipChain` check); a palette copies them, and scales only what is finer than a source. A `Texture2D`'s image has only
  its resident levels, so its size is `getResidentExtent`.
- What `loadMipChain` or `generateModelLods` returns is kept on disk (`cache/`, `MipCache.h`, `ModelLodCache.h`). A
  change to what either makes needs another `s_mipChainVersion` or `algorithmVersion`, or users keep the old result.
  The cache stays free of the engine (`derivedDataCache` check), and no failure of it may reach a load.
- A texture's image can be replaced between frames. Whatever keeps a descriptor of one compares `getImageVersion` and
  writes its frame slot's set again; the list of them is in the resources note. An id for ImGui is asked for each frame.
- Which levels a texture has is decided by `residency/`: `ResidencyPolicy.h` and `ResidencyPlanner` stay free of the
  engine and of textures (`textureResidency` check). Whatever samples a texture outside the renderer's object table
  notes its demand (`Texture::getDemand`), or the texture loses levels while it shows.
- `Texture`'s destructor retires its image, view, sampler and ImGui set whatever used them last; keep new ones there.
- Loading a model file goes through `importModel` (`objects/ModelImport.h`), which must stay free of the engine and the
  GPU so the `modelImport` check can compile it; `Model` only uploads what it returns.
- A glTF file's references are read through `ModelIOSystem` (`objects/`): the written name first, then percent-decoded
  only inside the model's folder. Keep that limit (`modelReferences` check); a model file is not trusted with paths.
- `AssetManager::createModel` validates in-memory vertices and indices and throws `std::invalid_argument`; keep
  input validation at that boundary.
- A class here that owns Vulkan objects derives from `DeviceObject` and destroys them in `destroyVulkanObjects()`, so
  the engine can destroy the device while the application still holds it. Its destructor retires only while
  `m_logicalDevice` is set, and a call that needs the GPU starts with `requireActive`.
- All `AssetManager` calls are on the frame thread.
