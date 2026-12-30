#include "VertexSnap.h"
#include <glm/common.hpp>
#include <glm/geometric.hpp>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <limits>

namespace vke {

  namespace {

    // The positions kept so far, in a hash table by the cell of a grid they are in
    class SnapGrid {
    public:
      SnapGrid(const size_t vertexCount,
               const glm::vec3 origin,
               const float distance)
        : m_origin(origin),
          m_distance(static_cast<double>(distance)),
          m_heads(std::bit_ceil(vertexCount * 2 + 1), s_none),
          m_next(vertexCount, s_none)
      {
      }

      // The kept position within reach of the vertex's, or the vertex's own, which is kept from now on
      [[nodiscard]] glm::vec3 snap(const std::vector<glm::vec3>& positions,
                                   const glm::vec3 position,
                                   const uint32_t vertex)
      {
        const glm::dvec3 center = (glm::dvec3(position) - m_origin) / cellSize();
        const double reach = m_distance / cellSize();
        const glm::dvec3 first = glm::floor(center - reach);
        const glm::dvec3 last = glm::floor(center + reach);

        // Mostly a single cell, as cells are much larger than the reach
        for (double x = first.x; x <= last.x; ++x)
        {
          for (double y = first.y; y <= last.y; ++y)
          {
            for (double z = first.z; z <= last.z; ++z)
            {
              if (const uint32_t kept = findInCell(positions, position, { x, y, z }); kept != s_none)
              {
                return positions[kept];
              }
            }
          }
        }

        uint32_t& head = m_heads[bucket(glm::floor(center))];
        m_next[vertex] = head;
        head = vertex;

        return position;
      }

    private:
      static constexpr uint32_t s_none = std::numeric_limits<uint32_t>::max();

      [[nodiscard]] double cellSize() const
      {
        return m_distance * s_snapCellReaches;
      }

      [[nodiscard]] size_t bucket(const glm::dvec3 cell) const
      {
        uint64_t hash = 0;

        // By bits. Adding 0 makes a negative zero positive.
        for (const double coordinate : { cell.x, cell.y, cell.z })
        {
          hash = (hash ^ std::bit_cast<uint64_t>(coordinate + 0.0)) * 0x9E3779B97F4A7C15ull;
          hash ^= hash >> 32;
        }

        return static_cast<size_t>(hash) & (m_heads.size() - 1);
      }

      [[nodiscard]] uint32_t findInCell(const std::vector<glm::vec3>& positions,
                                        const glm::vec3 position,
                                        const glm::dvec3 cell) const
      {
        for (uint32_t kept = m_heads[bucket(cell)]; kept != s_none; kept = m_next[kept])
        {
          const glm::dvec3 offset = glm::dvec3(positions[kept]) - glm::dvec3(position);

          if (glm::dot(offset, offset) <= m_distance * m_distance)
          {
            return kept;
          }
        }

        return s_none;
      }

      // One of the positions, so that cells are counted from the mesh however far from zero it is: past 2^53 cells,
      // the next one could not be told from the last
      glm::dvec3 m_origin;
      double m_distance;
      std::vector<uint32_t> m_heads;
      std::vector<uint32_t> m_next;
    };

  } // namespace

  std::vector<glm::vec3> snapPositions(const std::span<const Vertex> vertices,
                                       const float distance)
  {
    if (vertices.empty())
    {
      return {};
    }

    SnapGrid grid(vertices.size(), vertices.front().pos, distance);
    std::vector<glm::vec3> positions;
    positions.reserve(vertices.size());

    for (const Vertex& vertex : vertices)
    {
      positions.push_back(grid.snap(positions, vertex.pos, static_cast<uint32_t>(positions.size())));
    }

    return positions;
  }

} // namespace vke
