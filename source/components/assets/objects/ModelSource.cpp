#include "ModelSource.h"
#include "ModelImport.h"
#include "ModelLodCache.h"
#include "PackedModelCache.h"
#include "components/assets/cache/DerivedDataCache.h"
#include "utilities/JobPool.h"
#include <algorithm>
#include <optional>
#include <stdexcept>
#include <utility>

namespace vke {

  std::shared_ptr<const ModelGeometry> loadGeometry(const ModelSource& source)
  {
    if (source.geometry)
    {
      return source.geometry;
    }

    ImportedModel imported = importModel(source.path, source.orientation);

    if (modelLodCacheKey(imported.vertices, imported.indices).name != source.contentName)
    {
      throw std::runtime_error("The model file changed since it was loaded: " + source.path);
    }

    return std::make_shared<const ModelGeometry>(ModelGeometry {
      .vertices = std::move(imported.vertices),
      .indices = std::move(imported.indices)
    });
  }

  MadeLevels makeLevels(const ModelSource& source,
                        const CancellationToken& cancellation)
  {
    const std::vector<Vertex>& vertices = source.geometry->vertices;
    const std::vector<uint32_t>& indices = source.geometry->indices;

    MadeLevels made { .lods = loadModelLods(vertices, indices, source.cache.get(), cancellation) };

    if (cancellation.isCancelled())
    {
      return {};
    }

    made.levels = describeLevels(vertices.size(), indices, made.lods);
    made.stored = !keepsGeometry(!source.path.empty(), source.cache != nullptr, indices.size() / 3);

    if (made.stored)
    {
      made.contentName = modelLodCacheKey(vertices, indices).name;

      const CacheKey key = packedModelCacheKey(made.contentName);

      // One that does not change its levels never needs it
      if (!made.lods.levels.empty() && !source.cache->find(key))
      {
        cachePackedModel(*source.cache, key, made.levels, packModel(vertices, indices, made.lods, 0));
      }
    }

    return made;
  }

  namespace {

    // From the model's geometry, and stored if the cache should have had it
    PackedModel packGeometry(const ModelSource& source,
                             const std::span<const ModelLevel> levels,
                             const uint32_t finest,
                             const CancellationToken& cancellation)
    {
      const std::shared_ptr<const ModelGeometry> geometry = loadGeometry(source);
      const ModelLods lods = source.lods ? ModelLods {} : loadModelLods(geometry->vertices, geometry->indices,
                                                                        source.cache.get(), cancellation);
      const ModelLods& used = source.lods ? *source.lods : lods;

      if (cancellation.isCancelled())
      {
        return {};
      }

      if (!std::ranges::equal(describeLevels(geometry->vertices.size(), geometry->indices, used), levels))
      {
        throw std::runtime_error("The model's levels of detail came out differently");
      }

      if (source.geometry || !source.cache)
      {
        return packModel(geometry->vertices, geometry->indices, used, finest);
      }

      PackedModel packed = packModel(geometry->vertices, geometry->indices, used, 0);

      cachePackedModel(*source.cache, packedModelCacheKey(source.contentName), levels, packed);
      trimPackedModel(packed, levels, finest);

      return packed;
    }

  } // namespace

  PackedModel loadPackedModel(const ModelSource& source,
                              const std::span<const ModelLevel> levels,
                              const uint32_t finest,
                              const CancellationToken& cancellation)
  {
    if (cancellation.isCancelled())
    {
      return {};
    }

    if (!source.geometry && source.cache)
    {
      const CacheKey key = packedModelCacheKey(source.contentName);

      if (std::optional<PackedModel> cached = readPackedModel(*source.cache, key, levels, finest))
      {
        return std::move(*cached);
      }
    }

    return packGeometry(source, levels, finest, cancellation);
  }

} // namespace vke
