#include "ModelLodCache.h"
#include "components/assets/cache/DerivedDataCache.h"
#include "components/assets/cache/LittleEndian.h"
#include "utilities/Hash64.h"
#include "utilities/JobPool.h"
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <exception>
#include <memory>
#include <utility>
#include <vector>

namespace vke {

  namespace {

    // The numbers of a level in the entry
    constexpr size_t s_levelNumbers = 3;

    [[nodiscard]] std::span<const unsigned char> bytesOf(const std::vector<uint32_t>& values)
    {
      return { reinterpret_cast<const unsigned char*>(values.data()), values.size() * sizeof(uint32_t) };
    }

    // Whether the levels are ones generateModelLods could have made of a mesh and have so many indices together: each a
    // range of whole triangles right after the one before, fewer than there, with no smaller an error
    [[nodiscard]] bool areLevels(const std::vector<ModelLod>& levels,
                                 const uint64_t indexCount,
                                 const size_t meshIndexCount)
    {
      uint64_t first = 0;
      size_t previousCount = meshIndexCount;
      float previousError = 0.0f;

      for (const ModelLod& level : levels)
      {
        if (level.firstIndex != first || level.indexCount == 0 || level.indexCount % 3 != 0 ||
            level.indexCount >= previousCount || !std::isfinite(level.error) || level.error < previousError)
        {
          return false;
        }

        first += level.indexCount;
        previousCount = level.indexCount;
        previousError = level.error;
      }

      return first == indexCount;
    }

    // Without a branch per index, which would keep the compiler from vectorizing it
    [[nodiscard]] uint32_t largestIndex(const std::vector<uint32_t>& indices)
    {
      uint32_t largest = 0;

      for (const uint32_t index : indices)
      {
        largest = std::max(largest, index);
      }

      return largest;
    }

    [[nodiscard]] std::vector<ModelLod> readLevels(CacheFileReader& reader,
                                                   const size_t count)
    {
      std::vector<uint32_t> numbers(count * s_levelNumbers);
      std::vector<ModelLod> levels;

      if (!reader.readSections(0, 1, numbers.data()))
      {
        return levels;
      }

      swapToLittleEndian(numbers);

      for (size_t i = 0; i < numbers.size(); i += s_levelNumbers)
      {
        levels.push_back({
          .firstIndex = numbers[i],
          .indexCount = numbers[i + 1],
          .error = std::bit_cast<float>(numbers[i + 2])
        });
      }

      return levels;
    }

    // Whether the entry's sections have the sizes of so many levels and some indices
    [[nodiscard]] bool hasLodSections(const CacheFileReader& reader,
                                      const size_t levelCount)
    {
      return reader.getSectionCount() == 2 && levelCount <= s_maxModelLods &&
             reader.getSectionBytes(0) == levelCount * s_levelNumbers * sizeof(uint32_t) &&
             reader.getSectionBytes(1) % sizeof(uint32_t) == 0;
    }

    // The levels of a model of so many vertices and indices. Nothing is allocated for indices before the levels say
    // that they have that many, which a model's size bounds: each has fewer than the one before.
    [[nodiscard]] std::optional<ModelLods> readLods(CacheFileReader& reader,
                                                    const size_t vertexCount,
                                                    const size_t indexCount)
    {
      const auto [storedVertices, storedIndices, levelCount, unused] = reader.getInfo();

      if (storedVertices != vertexCount || storedIndices != indexCount || !hasLodSections(reader, levelCount))
      {
        return std::nullopt;
      }

      const uint64_t levelIndices = reader.getSectionBytes(1) / sizeof(uint32_t);
      ModelLods lods;
      lods.levels = readLevels(reader, levelCount);

      if (lods.levels.size() != levelCount || !areLevels(lods.levels, levelIndices, indexCount))
      {
        return std::nullopt;
      }

      lods.indices.resize(static_cast<size_t>(levelIndices));

      if (!reader.readSections(1, 1, lods.indices.data()))
      {
        return std::nullopt;
      }

      swapToLittleEndian(lods.indices);

      if (!lods.indices.empty() && largestIndex(lods.indices) >= vertexCount)
      {
        return std::nullopt;
      }

      return lods;
    }

  } // namespace

  CacheKey modelLodCacheKey(const std::span<const Vertex> vertices,
                            const std::span<const uint32_t> indices,
                            const LodPoses& poses)
  {
    // What the levels are made from, without the padding, which holds anything
    struct Used {
      std::array<float, 8> values;
    };

    std::array<Used, 128> gathered {};
    Hash64 hash;

    hash.update(static_cast<uint64_t>(CacheKind::modelLods)).update(vertices.size()).update(indices.size());

    for (size_t first = 0; first < vertices.size(); first += gathered.size())
    {
      const size_t count = std::min(vertices.size() - first, gathered.size());

      for (size_t i = 0; i < count; ++i)
      {
        const Vertex& vertex = vertices[first + i];

        gathered[i] = {{ vertex.pos.x, vertex.pos.y, vertex.pos.z, vertex.normal.x, vertex.normal.y, vertex.normal.z,
                         vertex.texCoord.x, vertex.texCoord.y }};
      }

      hash.update(gathered.data(), count * sizeof(Used));
    }

    hash.update(indices.data(), indices.size_bytes());

    for (const std::vector<glm::vec3>& pose : poses)
    {
      hash.update(pose.data(), std::span(pose).size_bytes());
    }

    return { .kind = CacheKind::modelLods, .name = hash.digest(), .stamp = modelLodVersion() };
  }

  std::optional<ModelLods> readCachedLods(DerivedDataCache& cache,
                                          const CacheKey& key,
                                          const size_t vertexCount,
                                          const size_t indexCount)
  {
    try
    {
      std::optional<CacheFileReader> reader = cache.find(key);
      std::optional<ModelLods> lods = reader ? readLods(*reader, vertexCount, indexCount) : std::nullopt;

      if (lods)
      {
        cache.countHit(key, reader->getBytesRead());
      }

      return lods;
    }
    catch (const std::exception&)
    {
      // No memory for them, which making them may find or say it lacks
      return std::nullopt;
    }
  }

  void cacheLods(DerivedDataCache& cache,
                 const CacheKey& key,
                 const size_t vertexCount,
                 const size_t indexCount,
                 const ModelLods& lods,
                 std::shared_ptr<CacheReceipt> receipt)
  {
    struct Stored {
      std::vector<uint32_t> levels;
      std::vector<uint32_t> indices;
    };

    try
    {
      const auto stored = std::make_shared<Stored>();
      stored->indices = lods.indices;

      for (const ModelLod& level : lods.levels)
      {
        stored->levels.insert(stored->levels.end(),
                              { level.firstIndex, level.indexCount, std::bit_cast<uint32_t>(level.error) });
      }

      swapToLittleEndian(stored->levels);
      swapToLittleEndian(stored->indices);

      cache.write({
        .key = key,
        .info = { static_cast<uint32_t>(vertexCount), static_cast<uint32_t>(indexCount),
                  static_cast<uint32_t>(lods.levels.size()), 0 },
        .sections = { bytesOf(stored->levels), bytesOf(stored->indices) },
        .owner = stored
      }, receipt);
    }
    catch (const std::exception&)
    {
      // No memory for a copy of them
      cache.countNotStored();
      finishReceipt(receipt, CacheReceipt::State::dropped);
    }
  }

  ModelLods loadModelLods(const std::span<const Vertex> vertices,
                          const std::span<const uint32_t> indices,
                          DerivedDataCache* cache,
                          const CancellationToken& cancellation,
                          const std::shared_ptr<CacheReceipt>& receipt,
                          const LodPoses& poses)
  {
    if (cache == nullptr || indices.size() / 3 < s_minCachedLodTriangles || cancellation.isCancelled())
    {
      finishReceipt(receipt, CacheReceipt::State::dropped);

      return generateModelLods(vertices, indices, cancellation, poses);
    }

    const CacheKey key = modelLodCacheKey(vertices, indices, poses);

    if (std::optional<ModelLods> cached = readCachedLods(*cache, key, vertices.size(), indices.size()))
    {
      finishReceipt(receipt, CacheReceipt::State::stored);

      return std::move(*cached);
    }

    ModelLods lods = generateModelLods(vertices, indices, cancellation, poses);

    // One that was cancelled may lack levels
    if (!cancellation.isCancelled())
    {
      cacheLods(*cache, key, vertices.size(), indices.size(), lods, receipt);
    }

    return lods;
  }

} // namespace vke
