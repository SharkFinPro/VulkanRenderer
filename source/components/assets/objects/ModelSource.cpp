#include "ModelSource.h"
#include "ModelImport.h"
#include "ModelLodCache.h"
#include "PackedModelCache.h"
#include "RigPose.h"
#include "components/assets/cache/DerivedDataCache.h"
#include "utilities/JobPool.h"
#include <algorithm>
#include <limits>
#include <optional>
#include <stdexcept>
#include <utility>
#include <vector>

namespace vke {

  namespace {

    // The part a rigged model file has for the bone, as rigPartFile gives it; null where it has none
    std::shared_ptr<const ModelGeometry> importRigPart(const ModelSource& source)
    {
      // The clips are not wanted, so they are sampled as little as can be, which no clip is too long for
      constexpr float sampleRate = std::numeric_limits<float>::min();
      const RiggedModelFile file = readRiggedModelFile(source.path.c_str(), source.orientation, sampleRate);
      const std::vector<BoneTransform> restPose = resolveRestPose(file.bones);

      for (size_t part = 0; part < file.parts.size(); ++part)
      {
        if (file.parts[part].bone == *source.rigBone)
        {
          return rigPartFile(file, part, restPose).geometry;
        }
      }

      return nullptr;
    }

    // What the model's file has now
    std::shared_ptr<const ModelGeometry> importGeometry(const ModelSource& source)
    {
      if (source.rigBone)
      {
        return importRigPart(source);
      }

      ImportedModel imported = importModel(source.path, source.orientation);

      return std::make_shared<const ModelGeometry>(ModelGeometry {
        .vertices = std::move(imported.vertices),
        .indices = std::move(imported.indices)
      });
    }

  } // namespace

  std::shared_ptr<const ModelGeometry> loadGeometry(const ModelSource& source)
  {
    if (source.geometry)
    {
      return source.geometry;
    }

    if (!source.packedLevels.empty())
    {
      if (std::optional<ModelGeometry> cached = readCachedGeometry(*source.cache, packedModelCacheKey(source.contentName),
                                                                   source.packedLevels))
      {
        return std::make_shared<const ModelGeometry>(std::move(*cached));
      }
    }

    std::shared_ptr<const ModelGeometry> geometry = importGeometry(source);

    if (!geometry || modelLodCacheKey(geometry->vertices, geometry->indices).name != source.contentName)
    {
      throw std::runtime_error("The model file changed since it was loaded: " + source.path);
    }

    return geometry;
  }

  MadeLevels makeLevels(const ModelSource& source,
                        const CancellationToken& cancellation)
  {
    const std::vector<Vertex>& vertices = source.geometry->vertices;
    const std::vector<uint32_t>& indices = source.geometry->indices;

    MadeLevels made;
    made.packed = !keepsGeometry(!source.path.empty(), source.cache != nullptr, indices.size() / 3);

    if (source.cache && indices.size() / 3 >= s_minCachedLodTriangles)
    {
      made.receipt = std::make_shared<CacheReceipt>();
    }

    made.lods = loadModelLods(vertices, indices, source.cache.get(), cancellation, made.packed ? nullptr : made.receipt);

    if (cancellation.isCancelled())
    {
      return {};
    }

    made.levels = describeLevels(vertices.size(), indices, made.lods);

    if (made.packed)
    {
      made.contentName = modelLodCacheKey(vertices, indices).name;

      const CacheKey key = packedModelCacheKey(made.contentName);

      if (source.cache->find(key))
      {
        made.receipt->finish(CacheReceipt::State::stored);
      }
      else
      {
        cachePackedModel(*source.cache, key, made.levels, packModel(vertices, indices, made.lods, 0), made.receipt);
      }
    }

    return made;
  }

  SourceHold settleSource(ModelSource& source,
                          MadeLevels& made)
  {
    source.contentName = made.contentName;
    source.lods = std::make_shared<const ModelLods>(std::move(made.lods));

    return {
      .receipt = std::move(made.receipt),
      .packedLevels = made.packed ? std::move(made.levels) : std::vector<ModelLevel> {}
    };
  }

  ReleasedSource releaseSource(ModelSource& source,
                               SourceHold& hold,
                               const bool keepsGeometry)
  {
    ReleasedSource released;

    if (!hold.receipt || hold.receipt->getState() != CacheReceipt::State::stored)
    {
      return released;
    }

    released.lods = std::exchange(source.lods, nullptr);

    if (!hold.packedLevels.empty())
    {
      source.packedLevels = std::move(hold.packedLevels);
      released.geometry = keepsGeometry ? nullptr : std::exchange(source.geometry, nullptr);
    }

    return released;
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

      // The entry is gone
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

    if (!source.packedLevels.empty())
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
