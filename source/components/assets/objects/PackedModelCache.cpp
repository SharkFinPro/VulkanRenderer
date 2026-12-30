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

    // Changes with what the sections hold
    constexpr uint64_t s_packedVersion = 2;

    // The sections of all levels' vertices, and of their indices, follow each other after the first
    [[nodiscard]] constexpr size_t orderSection(const size_t levelCount)
    {
      return 1 + 2 * levelCount;
    }

    static_assert(orderSection(s_maxModelLods + 1) < s_maxCacheSections);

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

    // Whether the entry is of a model with these levels
    [[nodiscard]] bool hasLevels(CacheFileReader& reader,
                                 const std::span<const ModelLevel> levels)
    {
      const auto [vertexCount, indexCount, storedCount, unused] = reader.getInfo();

      return vertexCount == levels.front().vertexCount && indexCount == levels.front().indexCount &&
             storedCount == levels.size() && reader.getSectionCount() == orderSection(levels.size()) + 1 &&
             readNumbers(reader, 0, 1, levels.size() * s_levelNumbers) == storedLevels(levels);
    }

    [[nodiscard]] std::optional<PackedModel> readModel(CacheFileReader& reader,
                                                       const std::span<const ModelLevel> levels,
                                                       const uint32_t finest)
    {
      if (!hasLevels(reader, levels))
      {
        return std::nullopt;
      }

      const size_t levelCount = levels.size();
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

    // Whether each of the numbers below their count is there once
    [[nodiscard]] bool isOrder(const std::vector<uint32_t>& numbers)
    {
      std::vector<bool> found(numbers.size());

      for (const uint32_t number : numbers)
      {
        if (number >= numbers.size() || found[number])
        {
          return false;
        }

        found[number] = true;
      }

      return true;
    }

    // Puts the vertices back where the model had them
    [[nodiscard]] std::optional<ModelGeometry> readGeometry(CacheFileReader& reader,
                                                            const std::span<const ModelLevel> levels)
    {
      if (!hasLevels(reader, levels))
      {
        return std::nullopt;
      }

      const size_t vertexCount = levels.front().vertexCount;
      const std::vector<Vertex> packed = loadedVertices(readNumbers(reader, 1, levels.size(),
                                                                    vertexCount * s_vertexNumbers));
      std::vector<uint32_t> order = readNumbers(reader, orderSection(levels.size()), 1, vertexCount);

      ModelGeometry geometry;
      // Of the finest level, which is the last
      geometry.indices = readNumbers(reader, orderSection(levels.size()) - 1, 1, levels.front().indexCount);
      swapToLittleEndian(order);
      swapToLittleEndian(geometry.indices);

      if (packed.empty() || order.size() != packed.size() || geometry.indices.empty() || !isOrder(order) ||
          std::ranges::max(geometry.indices) >= packed.size())
      {
        return std::nullopt;
      }

      geometry.vertices.resize(packed.size());

      for (size_t i = 0; i < packed.size(); ++i)
      {
        geometry.vertices[order[i]] = packed[i];
      }

      for (uint32_t& index : geometry.indices)
      {
        index = order[index];
      }

      return geometry;
    }

    // What parse makes of the entry, which is worth keeping if that is anything
    template <typename Parse>
    [[nodiscard]] auto readEntry(DerivedDataCache& cache,
                                 const CacheKey& key,
                                 const Parse& parse) -> decltype(parse(std::declval<CacheFileReader&>()))
    {
      try
      {
        std::optional<CacheFileReader> reader = cache.find(key);

        if (!reader)
        {
          return std::nullopt;
        }

        auto model = parse(*reader);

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

  } // namespace

  CacheKey packedModelCacheKey(const uint64_t contentName)
  {
    // The levels are in it, so whatever changes those makes it another entry's
    return {
      .kind = CacheKind::packedModel,
      .name = Hash64().update(static_cast<uint64_t>(CacheKind::packedModel)).update(contentName).digest(),
      .stamp = Hash64().update(modelLodVersion()).update(s_packedVersion).digest()
    };
  }

  void cachePackedModel(DerivedDataCache& cache,
                        const CacheKey& key,
                        const std::span<const ModelLevel> levels,
                        const PackedModel& model,
                        const std::shared_ptr<CacheReceipt>& receipt)
  {
    struct Stored {
      std::vector<uint32_t> levels;
      std::vector<uint32_t> vertices;
      std::vector<uint32_t> indices;
      std::vector<uint32_t> order;
    };

    try
    {
      const auto stored = std::make_shared<Stored>();
      stored->levels = storedLevels(levels);
      stored->vertices = storedVertices(model.vertices);
      stored->indices = model.indices;
      stored->order = model.modelVertices;
      swapToLittleEndian(stored->indices);
      swapToLittleEndian(stored->order);

      std::vector<std::span<const unsigned char>> sections;
      appendSections(sections, stored->levels, 1, [&](size_t) { return stored->levels.size(); });
      appendSections(sections, stored->vertices, levels.size(), [&](const size_t level) {
        return levels[level].vertexCount * s_vertexNumbers;
      });
      appendSections(sections, stored->indices, levels.size(), [&](const size_t level) {
        return static_cast<size_t>(firstPackedIndex(levels, static_cast<uint32_t>(level))) + levels[level].indexCount;
      });
      appendSections(sections, stored->order, 1, [&](size_t) { return stored->order.size(); });

      cache.write({
        .key = key,
        .info = { levels.front().vertexCount, levels.front().indexCount, static_cast<uint32_t>(levels.size()), 0 },
        .sections = std::move(sections),
        .owner = stored
      }, receipt);
    }
    catch (const std::exception&)
    {
      // No memory for a copy of it
      cache.countNotStored();
      finishReceipt(receipt, CacheReceipt::State::dropped);
    }
  }

  std::optional<PackedModel> readPackedModel(DerivedDataCache& cache,
                                             const CacheKey& key,
                                             const std::span<const ModelLevel> levels,
                                             const uint32_t finest)
  {
    return readEntry(cache, key, [&](CacheFileReader& reader) { return readModel(reader, levels, finest); });
  }

  std::optional<ModelGeometry> readCachedGeometry(DerivedDataCache& cache,
                                                  const CacheKey& key,
                                                  const std::span<const ModelLevel> levels)
  {
    return readEntry(cache, key, [levels](CacheFileReader& reader) { return readGeometry(reader, levels); });
  }

} // namespace vke
