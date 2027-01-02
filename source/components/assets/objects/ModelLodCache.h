#ifndef VKE_MODELLODCACHE_H
#define VKE_MODELLODCACHE_H

#include "ModelLod.h"
#include "components/assets/cache/CacheFile.h"
#include "components/pipelines/implementations/vertexInputs/Vertex.h"
#include <cstdint>
#include <memory>
#include <optional>
#include <span>

namespace vke {

  class CacheReceipt;
  class CancellationToken;
  class DerivedDataCache;

  // The levels of detail of models in the derived data cache. An entry's info is the number of the model's vertices, of
  // its indices and of its levels, and its sections are the levels (first index, index count and the bits of the error,
  // u32 each) and the indices of all of them (u32). Engine independent: checked by the derivedDataCache headless test.

  // Levels of smaller models are not stored: making them takes about as long as finding them
  inline constexpr size_t s_minCachedLodTriangles = 2048;

  // Names the geometry by its content, so models made in memory have levels in the cache too, and equal ones share
  // them. Poses that they are made for count as content. Reads all of it, which takes about a hundredth of the time that
  // making the levels does.
  [[nodiscard]] CacheKey modelLodCacheKey(std::span<const Vertex> vertices,
                                          std::span<const uint32_t> indices,
                                          const LodPoses& poses = {});

  // Nothing when the cache does not have them, or they do not fit a model of so many vertices and indices. They may
  // have no level: those of a mesh that does not simplify.
  [[nodiscard]] std::optional<ModelLods> readCachedLods(DerivedDataCache& cache,
                                                        const CacheKey& key,
                                                        size_t vertexCount,
                                                        size_t indexCount);

  // The receipt may be null
  void cacheLods(DerivedDataCache& cache,
                 const CacheKey& key,
                 size_t vertexCount,
                 size_t indexCount,
                 const ModelLods& lods,
                 std::shared_ptr<CacheReceipt> receipt = nullptr);

  // The levels as generateModelLods makes them, from the cache if it has them and else for it. The cache may be null.
  // The receipt, if there is one, says when the cache has them; a cancelled call may leave it waiting.
  [[nodiscard]] ModelLods loadModelLods(std::span<const Vertex> vertices,
                                        std::span<const uint32_t> indices,
                                        DerivedDataCache* cache,
                                        const CancellationToken& cancellation,
                                        const std::shared_ptr<CacheReceipt>& receipt = nullptr,
                                        const LodPoses& poses = {});

} // namespace vke

#endif //VKE_MODELLODCACHE_H
