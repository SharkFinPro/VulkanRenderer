#include "PackedModelCache.h"
#include "components/assets/cache/DerivedDataCache.h"
#include "components/assets/cache/LittleEndian.h"
#include "utilities/Hash64.h"
#include <algorithm>
#include <array>
#include <bit>
#include <exception>
#include <memory>
#include <utility>
#include <vector>

namespace vke {

  namespace {

    // The numbers of a level, and of a vertex, in the entry
    constexpr size_t s_levelNumbers = 3;
    constexpr size_t s_vertexNumbers = 8;

    // The sections of all levels' vertices, and of their indices, follow each other after the first
    static_assert(1 + 2 * (s_maxModelLods + 1) <= s_maxCacheSections);

    [[nodiscard]] std::vector<uint32_t> storedLevels(const std::span<const ModelLevel> levels)
    {
      std::vector<uint32_t> numbers;

      for (const ModelLevel& level : levels)
      {
        numbers.insert(numbers.end(), { level.vertexCount, level.indexCount, std::bit_cast<uint32_t>(level.error) });
      }

      swapToLittleEndian(numbers);

      return numbers;
    }

    // Without the padding, a third of a vertex
    [[nodiscard]] std::vector<uint32_t> storedVertices(const std::span<const Vertex> vertices)
    {
      std::vector<uint32_t> numbers;
      numbers.reserve(vertices.size() * s_vertexNumbers);

      for (const Vertex& vertex : vertices)
      {
        const std::array<float, s_vertexNumbers> values {{
          vertex.pos.x, vertex.pos.y, vertex.pos.z, vertex.normal.x, vertex.normal.y, vertex.normal.z,
          vertex.texCoord.x, vertex.texCoord.y
        }};

        for (const float value : values)
        {
          numbers.push_back(std::bit_cast<uint32_t>(value));
        }
      }

      swapToLittleEndian(numbers);

      return numbers;
    }

    [[nodiscard]] std::vector<Vertex> loadedVertices(std::vector<uint32_t> numbers)
    {
      swapToLittleEndian(numbers);

      std::vector<Vertex> vertices(numbers.size() / s_vertexNumbers);

      for (size_t i = 0; i < vertices.size(); ++i)
      {
        const auto value = [&numbers, first = i * s_vertexNumbers](const size_t component) {
          return std::bit_cast<float>(numbers[first + component]);
        };

        vertices[i].pos = { value(0), value(1), value(2) };
        vertices[i].normal = { value(3), value(4), value(5) };
        vertices[i].texCoord = { value(6), value(7) };
      }

      return vertices;
    }

    // Splits data into a section for each level, the coarsest first, that ends where endOf says
    template <typename EndOf>
    void appendSections(std::vector<std::span<const unsigned char>>& sections,
                        const std::vector<uint32_t>& data,
                        const size_t levelCount,
                        const EndOf& endOf)
    {
      const auto* bytes = reinterpret_cast<const unsigned char*>(data.data());
      size_t begin = 0;

      for (size_t level = levelCount; level > 0; --level)
      {
        const size_t end = endOf(level - 1);

        sections.emplace_back(bytes + begin * sizeof(uint32_t), (end - begin) * sizeof(uint32_t));
        begin = end;
      }
    }

    // Reads count sections from first on, which must be of so many numbers together. Empty when they are not.
    [[nodiscard]] std::vector<uint32_t> readNumbers(CacheFileReader& reader,
                                                    const size_t first,
                                                    const size_t count,
                                                    const size_t numberCount)
    {
      uint64_t bytes = 0;

      for (size_t section = first; section < first + count; ++section)
      {
        bytes += reader.getSectionBytes(section);
      }

      std::vector<uint32_t> numbers;

      if (bytes != numberCount * sizeof(uint32_t))
      {
        return numbers;
      }

      numbers.resize(numberCount);

      if (!reader.readSections(first, count, numbers.data()))
      {
        numbers.clear();
      }

      return numbers;
    }

    [[nodiscard]] std::optional<PackedModel> readModel(CacheFileReader& reader,
                                                       const std::span<const ModelLevel> levels,
                                                       const uint32_t finest)
    {
      const size_t levelCount = levels.size();
      const auto [vertexCount, indexCount, storedCount, unused] = reader.getInfo();

      if (vertexCount != levels.front().vertexCount || indexCount != levels.front().indexCount ||
          storedCount != levelCount || reader.getSectionCount() != 1 + 2 * levelCount ||
          readNumbers(reader, 0, 1, levelCount * s_levelNumbers) != storedLevels(levels))
      {
        return std::nullopt;
      }

      const size_t readCount = levelCount - finest;
      const ModelLevel& level = levels[finest];

      PackedModel model { .finest = finest };
      model.vertices = loadedVertices(readNumbers(reader, 1, readCount, level.vertexCount * s_vertexNumbers));
      model.indices = readNumbers(reader, 1 + levelCount, readCount,
                                  static_cast<size_t>(firstPackedIndex(levels, finest)) + level.indexCount);
      swapToLittleEndian(model.indices);

      if (model.vertices.empty() || model.indices.empty() ||
          std::ranges::max(model.indices) >= model.vertices.size())
      {
        return std::nullopt;
      }

      return model;
    }

  } // namespace

  CacheKey packedModelCacheKey(const uint64_t contentName)
  {
    // The levels are in it, so whatever changes those makes it another entry's
    return {
      .kind = CacheKind::packedModel,
      .name = Hash64().update(static_cast<uint64_t>(CacheKind::packedModel)).update(contentName).digest(),
      .stamp = modelLodVersion()
    };
  }

  void cachePackedModel(DerivedDataCache& cache,
                        const CacheKey& key,
                        const std::span<const ModelLevel> levels,
                        const PackedModel& model)
  {
    struct Stored {
      std::vector<uint32_t> levels;
      std::vector<uint32_t> vertices;
      std::vector<uint32_t> indices;
    };

    try
    {
      const auto stored = std::make_shared<Stored>();
      stored->levels = storedLevels(levels);
      stored->vertices = storedVertices(model.vertices);
      stored->indices = model.indices;
      swapToLittleEndian(stored->indices);

      std::vector<std::span<const unsigned char>> sections;
      appendSections(sections, stored->levels, 1, [&](size_t) { return stored->levels.size(); });
      appendSections(sections, stored->vertices, levels.size(), [&](const size_t level) {
        return levels[level].vertexCount * s_vertexNumbers;
      });
      appendSections(sections, stored->indices, levels.size(), [&](const size_t level) {
        return static_cast<size_t>(firstPackedIndex(levels, static_cast<uint32_t>(level))) + levels[level].indexCount;
      });

      cache.write({
        .key = key,
        .info = { levels.front().vertexCount, levels.front().indexCount, static_cast<uint32_t>(levels.size()), 0 },
        .sections = std::move(sections),
        .owner = stored
      });
    }
    catch (const std::exception&)
    {
      // No memory for a copy of it
      cache.countNotStored();
    }
  }

  std::optional<PackedModel> readPackedModel(DerivedDataCache& cache,
                                             const CacheKey& key,
                                             const std::span<const ModelLevel> levels,
                                             const uint32_t finest)
  {
    try
    {
      std::optional<CacheFileReader> reader = cache.find(key);
      std::optional<PackedModel> model = reader ? readModel(*reader, levels, finest) : std::nullopt;

      if (model)
      {
        cache.countHit(key, reader->getBytesRead());
      }

      return model;
    }
    catch (const std::exception&)
    {
      // No memory for it, which importing the model may find or say it lacks
      return std::nullopt;
    }
  }

} // namespace vke
