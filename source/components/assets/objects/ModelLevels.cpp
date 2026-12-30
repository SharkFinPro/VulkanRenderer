#include "ModelLevels.h"
#include <algorithm>
#include <limits>

namespace vke {

  namespace {

    constexpr uint32_t s_unused = std::numeric_limits<uint32_t>::max();

    // Gives vertices numbers in the order they are first asked for
    class VertexNumbers {
    public:
      explicit VertexNumbers(const size_t vertexCount)
        : m_numbers(vertexCount, s_unused)
      {
      }

      [[nodiscard]] uint32_t numberOf(const uint32_t vertex)
      {
        if (m_numbers[vertex] == s_unused)
        {
          m_numbers[vertex] = m_count++;
        }

        return m_numbers[vertex];
      }

      [[nodiscard]] uint32_t getCount() const
      {
        return m_count;
      }

      // The vertices in the order of their numbers
      [[nodiscard]] std::vector<Vertex> gather(const std::span<const Vertex> vertices) const
      {
        std::vector<Vertex> gathered(m_count);

        for (size_t i = 0; i < vertices.size(); ++i)
        {
          if (m_numbers[i] != s_unused)
          {
            gathered[m_numbers[i]] = vertices[i];
          }
        }

        return gathered;
      }

      // The vertex that has each number
      [[nodiscard]] std::vector<uint32_t> inverse() const
      {
        std::vector<uint32_t> inverted(m_count);

        for (uint32_t i = 0; i < m_numbers.size(); ++i)
        {
          if (m_numbers[i] != s_unused)
          {
            inverted[m_numbers[i]] = i;
          }
        }

        return inverted;
      }

    private:
      std::vector<uint32_t> m_numbers;
      uint32_t m_count = 0;
    };

    [[nodiscard]] std::span<const uint32_t> indicesOf(const std::span<const uint32_t> indices,
                                                      const ModelLods& lods,
                                                      const uint32_t level)
    {
      if (level == 0)
      {
        return indices;
      }

      const ModelLod& lod = lods.levels[level - 1];

      return std::span(lods.indices).subspan(lod.firstIndex, lod.indexCount);
    }

    [[nodiscard]] uint64_t indexCountDownTo(const std::span<const ModelLevel> levels,
                                            const uint32_t finest)
    {
      uint64_t count = 0;

      for (const ModelLevel& level : levels.subspan(finest))
      {
        count += level.indexCount;
      }

      return count;
    }

  } // namespace

  std::vector<ModelLevel> describeLevels(const size_t vertexCount,
                                         const std::span<const uint32_t> indices,
                                         const ModelLods& lods)
  {
    std::vector<ModelLevel> levels(lods.levels.size() + 1);
    // Every vertex, used or not, as the model was uploaded with
    levels.front() = { .vertexCount = static_cast<uint32_t>(vertexCount),
                       .indexCount = static_cast<uint32_t>(indices.size()) };

    VertexNumbers numbers(vertexCount);

    for (size_t level = lods.levels.size(); level > 0; --level)
    {
      for (const uint32_t index : indicesOf(indices, lods, static_cast<uint32_t>(level)))
      {
        static_cast<void>(numbers.numberOf(index));
      }

      const ModelLod& lod = lods.levels[level - 1];

      levels[level] = { .vertexCount = numbers.getCount(), .indexCount = lod.indexCount, .error = lod.error };
    }

    return levels;
  }

  PackedModel packModel(const std::span<const Vertex> vertices,
                        const std::span<const uint32_t> indices,
                        const ModelLods& lods,
                        const uint32_t finest)
  {
    PackedModel packed { .finest = finest };
    VertexNumbers numbers(vertices.size());

    for (auto level = static_cast<uint32_t>(lods.levels.size()) + 1; level > finest; --level)
    {
      for (const uint32_t index : indicesOf(indices, lods, level - 1))
      {
        packed.indices.push_back(numbers.numberOf(index));
      }
    }

    // Whatever no triangle uses is part of the model too
    for (uint32_t vertex = 0; finest == 0 && vertex < vertices.size(); ++vertex)
    {
      static_cast<void>(numbers.numberOf(vertex));
    }

    packed.vertices = numbers.gather(vertices);

    if (finest == 0)
    {
      packed.modelVertices = numbers.inverse();
    }

    return packed;
  }

  void trimPackedModel(PackedModel& model,
                       const std::span<const ModelLevel> levels,
                       const uint32_t finest)
  {
    if (finest <= model.finest)
    {
      return;
    }

    model.vertices.resize(levels[finest].vertexCount);
    model.indices.resize(static_cast<size_t>(indexCountDownTo(levels, finest)));
    model.modelVertices = {};
    model.finest = finest;
  }

  uint32_t firstPackedIndex(const std::span<const ModelLevel> levels,
                            const uint32_t level)
  {
    return static_cast<uint32_t>(indexCountDownTo(levels, level + 1));
  }

  uint64_t packedBytes(const std::span<const ModelLevel> levels,
                       const uint32_t finest)
  {
    return static_cast<uint64_t>(levels[finest].vertexCount) * sizeof(Vertex) +
           indexCountDownTo(levels, finest) * sizeof(uint32_t);
  }

  uint32_t floorLevel(const std::span<const ModelLevel> levels)
  {
    auto level = static_cast<uint32_t>(levels.size() - 1);

    while (level > 0 && levels[level - 1].indexCount / 3 <= s_residentLodTriangles)
    {
      --level;
    }

    return level;
  }

} // namespace vke
