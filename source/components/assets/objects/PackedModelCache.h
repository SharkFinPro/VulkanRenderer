#ifndef VKE_PACKEDMODELCACHE_H
#define VKE_PACKEDMODELCACHE_H

#include "ModelLevels.h"
#include "ModelLodCache.h"
#include "components/assets/cache/CacheFile.h"
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>

namespace vke {

  class DerivedDataCache;

  // The geometry of models in the derived data cache, for their levels to come back from without the model's file. An
  // entry's info is the number of the model's vertices, of its indices and of its levels, the model itself included. Its
  // sections are the levels (vertex count, index count and the bits of the error, u32 each), then for each level, the
  // coarsest first, the vertices it has beside those of the coarser ones (position, normal and texture coordinates,
  // eight floats), and after all of those the indices of each. So a coarse level is read without the finer ones. Engine
  // independent: checked by the derivedDataCache headless test.

  // contentName is modelLodCacheKey's name, which the model's content gives it
  [[nodiscard]] CacheKey packedModelCacheKey(uint64_t contentName);

  // Stores the model, packed with all of its levels
  void cachePackedModel(DerivedDataCache& cache,
                        const CacheKey& key,
                        std::span<const ModelLevel> levels,
                        const PackedModel& model);

  // The model with the levels from finest on. Nothing when the cache does not have it or it has other levels.
  [[nodiscard]] std::optional<PackedModel> readPackedModel(DerivedDataCache& cache,
                                                           const CacheKey& key,
                                                           std::span<const ModelLevel> levels,
                                                           uint32_t finest);

  // Whether the CPU has to keep a model's geometry: what is made of it again when levels change is read from the derived
  // data cache, or from the model's file when it is gone there. Without the cache that would take as long as loading the
  // model and making its levels each time, and without a file nothing else has it for sure.
  [[nodiscard]] constexpr bool keepsGeometry(const bool hasFile,
                                             const bool hasCache,
                                             const size_t triangles)
  {
    return !hasFile || !hasCache || triangles < s_minCachedLodTriangles;
  }

} // namespace vke

#endif //VKE_PACKEDMODELCACHE_H
