#include "RigSmoothing.h"
#include <glm/geometric.hpp>
#include <glm/vec3.hpp>
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <span>
#include <stdexcept>
#include <unordered_map>
#include <utility>
#include <vector>

namespace vke {

  namespace {

    using PointTriangle = std::array<uint32_t, 3>;

    // The share of their areas that triangles have to face one way with for a normal, far above what rounding leaves
    constexpr double s_cancelled = 1e-6;

    using SkinWords = std::array<uint32_t, 4>;

    // The position by its bits, so that one that is not finite equals itself, then the joints and weights
    using PointKey = std::array<uint32_t, 7>;

    struct PointHash {
      size_t operator()(const PointKey& key) const
      {
        uint64_t hash = 0;

        for (const uint32_t part : key)
        {
          hash = (hash ^ part) * 0x9E3779B97F4A7C15ull;
          hash ^= hash >> 32;
        }

        return std::hash<uint64_t> {}(hash);
      }
    };

    [[nodiscard]] PointKey keyOf(const glm::vec3 position,
                                 const SkinVertex& skin)
    {
      const auto words = std::bit_cast<SkinWords>(skin);

      // Adding 0 makes -0 the 0 it is equal to
      return { std::bit_cast<uint32_t>(position.x + 0.0f), std::bit_cast<uint32_t>(position.y + 0.0f),
               std::bit_cast<uint32_t>(position.z + 0.0f), words[0], words[1], words[2], words[3] };
    }

    void requireCount(const bool matches,
                      const char* message)
    {
      if (!matches)
      {
        throw std::invalid_argument(message);
      }
    }

    [[nodiscard]] bool isFinite(const glm::vec3 v)
    {
      return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
    }

    // Exporters write a split vertex's position once for each side, so the copies are exactly equal
    void findPoints(const std::span<const Vertex> vertices,
                    const std::span<const SkinVertex> skin,
                    SmoothingMesh& mesh)
    {
      std::unordered_map<PointKey, uint32_t, PointHash> known;
      known.reserve(vertices.size());
      mesh.points.reserve(vertices.size());

      for (size_t i = 0; i < vertices.size(); ++i)
      {
        const auto [point, added] = known.try_emplace(keyOf(vertices[i].pos, skin[i]),
                                                      static_cast<uint32_t>(mesh.vertices.size()));
        mesh.points.push_back(point->second);

        if (added)
        {
          mesh.vertices.push_back(static_cast<uint32_t>(i));
        }
      }
    }

    [[nodiscard]] std::vector<PointTriangle> findTriangles(const SmoothingMesh& mesh,
                                                           const std::span<const Vertex> vertices,
                                                           const std::span<const uint32_t> indices)
    {
      std::vector<PointTriangle> triangles;
      triangles.reserve(indices.size() / 3);

      for (size_t i = 0; i < indices.size(); i += 3)
      {
        const PointTriangle triangle { mesh.points[indices[i]], mesh.points[indices[i + 1]],
                                       mesh.points[indices[i + 2]] };
        const bool apart = triangle[0] != triangle[1] && triangle[1] != triangle[2] && triangle[2] != triangle[0];

        if (apart && isFinite(vertices[indices[i]].pos) && isFinite(vertices[indices[i + 1]].pos) &&
            isFinite(vertices[indices[i + 2]].pos))
        {
          triangles.push_back(triangle);
        }
      }

      return triangles;
    }

    void findCorners(const std::vector<PointTriangle>& triangles,
                     SmoothingMesh& mesh)
    {
      mesh.firstCorners.assign(mesh.vertices.size() + 1, 0);

      for (const PointTriangle& triangle : triangles)
      {
        for (const uint32_t point : triangle)
        {
          ++mesh.firstCorners[size_t { point } + 1];
        }
      }

      for (size_t i = 1; i < mesh.firstCorners.size(); ++i)
      {
        mesh.firstCorners[i] += mesh.firstCorners[i - 1];
      }

      mesh.corners.resize(mesh.firstCorners.back());
      std::vector<uint32_t> nextFree = mesh.firstCorners;

      for (const auto& [a, b, c] : triangles)
      {
        mesh.corners[nextFree[a]++] = { .next = b, .last = c };
        mesh.corners[nextFree[b]++] = { .next = c, .last = a };
        mesh.corners[nextFree[c]++] = { .next = a, .last = b };
      }
    }

    void findNeighbors(SmoothingMesh& mesh)
    {
      std::vector<uint32_t> around;
      mesh.firstNeighbors.reserve(mesh.vertices.size() + 1);
      mesh.firstNeighbors.push_back(0);

      for (size_t point = 0; point < mesh.vertices.size(); ++point)
      {
        around.clear();

        for (uint32_t i = mesh.firstCorners[point]; i < mesh.firstCorners[point + 1]; ++i)
        {
          around.push_back(mesh.corners[i].next);
          around.push_back(mesh.corners[i].last);
        }

        std::sort(around.begin(), around.end());
        mesh.neighbors.insert(mesh.neighbors.end(), around.begin(), std::unique(around.begin(), around.end()));
        mesh.firstNeighbors.push_back(static_cast<uint32_t>(mesh.neighbors.size()));
      }
    }

    [[nodiscard]] glm::vec3 findNormal(const SmoothingMesh& mesh,
                                       const std::span<const glm::vec3> positions,
                                       const size_t point)
    {
      glm::dvec3 sum(0.0);
      double area = 0.0;
      const glm::dvec3 position(positions[point]);

      for (uint32_t i = mesh.firstCorners[point]; i < mesh.firstCorners[point + 1]; ++i)
      {
        const auto [next, last] = mesh.corners[i];
        const glm::dvec3 face = glm::cross(glm::dvec3(positions[next]) - position,
                                           glm::dvec3(positions[last]) - position);
        sum += face;
        area += glm::length(face);
      }

      const double length = glm::length(sum);

      return length > s_cancelled * area ? glm::vec3(sum / length) : glm::vec3(0.0f);
    }

  } // namespace

  SmoothingMesh makeSmoothingMesh(const std::span<const Vertex> vertices,
                                  const std::span<const SkinVertex> skin,
                                  const std::span<const uint32_t> indices)
  {
    requireCount(skin.size() == vertices.size(), "makeSmoothingMesh: there is not a SkinVertex for each vertex");

    if (indices.size() % 3 != 0)
    {
      throw std::invalid_argument("makeSmoothingMesh: the indices are not of whole triangles");
    }

    if (std::ranges::any_of(indices, [&vertices](const uint32_t index) { return index >= vertices.size(); }))
    {
      throw std::invalid_argument("makeSmoothingMesh: an index is of no vertex");
    }

    SmoothingMesh mesh;
    findPoints(vertices, skin, mesh);
    findCorners(findTriangles(mesh, vertices, indices), mesh);
    findNeighbors(mesh);

    return mesh;
  }

  float measureSmoothingStep(const SmoothingMesh& mesh,
                             const std::span<const Vertex> vertices)
  {
    requireCount(vertices.size() == mesh.points.size(), "measureSmoothingStep: these are not the mesh's vertices");

    if (mesh.neighbors.empty())
    {
      return 0.0f;
    }

    double sum = 0.0;

    for (size_t point = 0; point < mesh.vertices.size(); ++point)
    {
      const glm::dvec3 position(vertices[mesh.vertices[point]].pos);

      for (uint32_t i = mesh.firstNeighbors[point]; i < mesh.firstNeighbors[point + 1]; ++i)
      {
        const glm::dvec3 edge = glm::dvec3(vertices[mesh.vertices[mesh.neighbors[i]]].pos) - position;
        sum += glm::dot(edge, edge);
      }
    }

    return static_cast<float>(std::sqrt(sum / static_cast<double>(mesh.neighbors.size())));
  }

  uint32_t countSmoothingPasses(const float step,
                                const float reach)
  {
    if (!std::isfinite(step) || step < 0.0f || !std::isfinite(reach) || reach < 0.0f)
    {
      throw std::invalid_argument("countSmoothingPasses: the step and the reach have to be finite and not negative");
    }

    if (step == 0.0f || step > reach)
    {
      return 0;
    }

    const double steps = double { reach } / step;
    const double pairs = std::min(std::round(steps * steps / 2.0), s_maxSmoothingPasses / 2.0);

    return 2 * static_cast<uint32_t>(pairs);
  }

  std::vector<glm::vec3> smoothPoints(const SmoothingMesh& mesh,
                                      std::vector<glm::vec3> positions,
                                      const uint32_t passes)
  {
    requireCount(positions.size() == mesh.vertices.size(), "smoothPoints: there is not a position for each point");

    std::vector<glm::vec3> smoothed = positions;

    for (uint32_t pass = 0; pass < passes; ++pass)
    {
      for (size_t point = 0; point < positions.size(); ++point)
      {
        const uint32_t first = mesh.firstNeighbors[point];
        const uint32_t end = mesh.firstNeighbors[point + 1];

        if (first == end)
        {
          continue;
        }

        glm::vec3 sum(0.0f);

        for (uint32_t i = first; i < end; ++i)
        {
          sum += positions[mesh.neighbors[i]];
        }

        smoothed[point] = sum / static_cast<float>(end - first);
      }

      std::swap(positions, smoothed);
    }

    return positions;
  }

  std::vector<SmoothingRest> measureSmoothingRest(const SmoothingMesh& mesh,
                                                  const std::span<const Vertex> vertices,
                                                  const uint32_t passes)
  {
    requireCount(vertices.size() == mesh.points.size(), "measureSmoothingRest: these are not the mesh's vertices");

    std::vector<glm::vec3> positions;
    positions.reserve(mesh.vertices.size());

    for (const uint32_t vertex : mesh.vertices)
    {
      positions.push_back(vertices[vertex].pos);
    }

    const std::vector<glm::vec3> smoothed = smoothPoints(mesh, positions, passes);
    std::vector<SmoothingRest> rest(positions.size());

    for (size_t point = 0; point < rest.size(); ++point)
    {
      // One without neighbors, which may not be finite, was not moved
      if (mesh.firstNeighbors[point] < mesh.firstNeighbors[point + 1])
      {
        rest[point].offset = positions[point] - smoothed[point];
        rest[point].normal = findNormal(mesh, positions, point);
      }
    }

    return rest;
  }

} // namespace vke
