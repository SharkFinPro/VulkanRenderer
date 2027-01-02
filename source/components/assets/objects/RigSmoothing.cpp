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
    using SkinWords = std::array<uint32_t, 4>;

    // How far apart the copies of one position may be, as a share of the largest coordinate: several times what rounding
    // does to them where each is worked out by itself, as at both ends of a turn around a tube
    constexpr double s_sharedDistance = 1e-6;

    // The cell of a grid that a position is in, then the joints and weights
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

    // A grid of cells several times as wide as the copies of a position are apart
    struct Grid {
      double distance = 0.0;
      double cell = 1.0;
    };

    [[nodiscard]] PointKey keyOf(const glm::dvec3 position,
                                 const SkinWords& skin,
                                 const Grid& grid)
    {
      const auto cellOf = [&](const double coordinate) {
        return std::bit_cast<uint32_t>(static_cast<int32_t>(std::lround(coordinate / grid.cell)));
      };

      return { cellOf(position.x), cellOf(position.y), cellOf(position.z), skin[0], skin[1], skin[2], skin[3] };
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

    [[nodiscard]] Grid makeGrid(const std::span<const Vertex> vertices)
    {
      double largest = 0.0;

      for (const Vertex& vertex : vertices)
      {
        if (isFinite(vertex.pos))
        {
          largest = std::max({ largest, std::abs(double { vertex.pos.x }), std::abs(double { vertex.pos.y }),
                               std::abs(double { vertex.pos.z }) });
        }
      }

      const double distance = s_sharedDistance * largest;

      return { .distance = distance, .cell = largest > 0.0 ? 4.0 * distance : 1.0 };
    }

    using KnownPoints = std::unordered_map<PointKey, uint32_t, PointHash>;

    // In every cell that one of its copies could be in
    void addKnownPoint(KnownPoints& known,
                       const glm::dvec3 position,
                       const SkinWords& skin,
                       const Grid& grid,
                       const uint32_t point)
    {
      for (uint32_t corner = 0; corner < 8; ++corner)
      {
        const glm::dvec3 side((corner & 1u) != 0 ? 1.0 : -1.0, (corner & 2u) != 0 ? 1.0 : -1.0,
                              (corner & 4u) != 0 ? 1.0 : -1.0);
        known.try_emplace(keyOf(position + side * grid.distance, skin, grid), point);
      }
    }

    void findPoints(const std::span<const Vertex> vertices,
                    const std::span<const SkinVertex> skin,
                    SmoothingMesh& mesh)
    {
      const Grid grid = makeGrid(vertices);
      KnownPoints known;
      known.reserve(vertices.size());
      mesh.points.reserve(vertices.size());

      for (size_t i = 0; i < vertices.size(); ++i)
      {
        const glm::dvec3 position(vertices[i].pos);
        const auto words = std::bit_cast<SkinWords>(skin[i]);
        const bool finite = isFinite(vertices[i].pos);

        if (finite)
        {
          if (const auto found = known.find(keyOf(position, words, grid)); found != known.end())
          {
            mesh.points.push_back(found->second);
            continue;
          }
        }

        const auto point = static_cast<uint32_t>(mesh.vertices.size());
        mesh.points.push_back(point);
        mesh.vertices.push_back(static_cast<uint32_t>(i));

        if (finite)
        {
          addKnownPoint(known, position, words, grid, point);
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

    void findNeighbors(const std::vector<PointTriangle>& triangles,
                       SmoothingMesh& mesh)
    {
      std::vector<std::pair<uint32_t, uint32_t>> pairs;
      pairs.reserve(triangles.size() * 6);

      for (const auto& [a, b, c] : triangles)
      {
        pairs.insert(pairs.end(), { { a, b }, { b, a }, { b, c }, { c, b }, { c, a }, { a, c } });
      }

      std::sort(pairs.begin(), pairs.end());
      pairs.erase(std::unique(pairs.begin(), pairs.end()), pairs.end());

      mesh.firstNeighbors.assign(mesh.vertices.size() + 1, 0);
      mesh.neighbors.reserve(pairs.size());

      for (const auto& [point, neighbor] : pairs)
      {
        ++mesh.firstNeighbors[size_t { point } + 1];
        mesh.neighbors.push_back(neighbor);
      }

      for (size_t i = 1; i < mesh.firstNeighbors.size(); ++i)
      {
        mesh.firstNeighbors[i] += mesh.firstNeighbors[i - 1];
      }
    }

    // A point's share of a joint, and the positions that came with it, each times its own share
    struct Share {
      uint32_t joint = 0;
      float weight = 0.0f;
      glm::vec3 position { 0.0f };
    };

    using Shares = std::vector<Share>;

    void addShare(Shares& shares,
                  const Share& added)
    {
      const auto known = std::ranges::find(shares, added.joint, &Share::joint);

      if (known == shares.end())
      {
        shares.push_back(added);
        return;
      }

      known->weight += added.weight;
      known->position += added.position;
    }

    [[nodiscard]] Shares sharesOf(const glm::vec3 position,
                                  const SkinVertex& skin)
    {
      Shares shares;

      for (size_t i = 0; i < skin.weights.size(); ++i)
      {
        if (skin.weights[i] > 0)
        {
          const float weight = static_cast<float>(skin.weights[i]) / static_cast<float>(s_skinWeightOne);
          addShare(shares, { .joint = skin.joints[i], .weight = weight, .position = position * weight });
        }
      }

      return shares;
    }

    // One pass, from one shares to the other
    void passShares(const SmoothingMesh& mesh,
                    const std::vector<Shares>& from,
                    std::vector<Shares>& to)
    {
      for (size_t point = 0; point < to.size(); ++point)
      {
        const uint32_t first = mesh.firstNeighbors[point];
        const uint32_t end = mesh.firstNeighbors[point + 1];

        if (first == end)
        {
          continue;
        }

        to[point].clear();

        for (uint32_t i = first; i < end; ++i)
        {
          for (const Share& share : from[mesh.neighbors[i]])
          {
            addShare(to[point], share);
          }
        }

        for (Share& share : to[point])
        {
          share.weight /= static_cast<float>(end - first);
          share.position /= static_cast<float>(end - first);
        }
      }
    }

    // Puts the largest first and gives it what the smallest have, so that the point stays where it is at rest
    void dropSmallShares(Shares& shares)
    {
      std::ranges::sort(shares, std::greater<> {}, &Share::weight);

      while (shares.size() > 1 && shares.back().weight < s_leastSmoothedShare)
      {
        shares.front().weight += shares.back().weight;
        shares.front().position += shares.back().position;
        shares.pop_back();
      }
    }

    void addSmoothedPoint(const Shares& shares,
                          const glm::vec3 position,
                          SmoothedSkin& smoothed)
    {
      glm::vec3 offset = position;
      // The others are rounded down and the largest takes what is left, as in packSkinVertex
      int32_t left = s_skinWeightOne;
      const size_t first = smoothed.parts.size();

      for (const Share& share : shares)
      {
        const auto weight = static_cast<uint16_t>(share.weight * static_cast<float>(s_skinWeightOne));
        smoothed.parts.push_back({ .position = share.position, .joint = static_cast<uint16_t>(share.joint),
                                   .weight = weight });
        offset -= share.position;
        left -= weight;
      }

      smoothed.parts[first].weight = static_cast<uint16_t>(smoothed.parts[first].weight + left);
      smoothed.points.push_back({ .offset = offset, .firstPart = static_cast<uint32_t>(first) });
    }

    // Whether smoothing leaves the point with its own one joint, or no vertex near it has a weight
    [[nodiscard]] bool isLeftAlone(const Shares& shares,
                                   const SkinVertex& skin)
    {
      return shares.empty() || (shares.size() == 1 && skin.weights[0] == s_skinWeightOne &&
                                skin.joints[0] == shares.front().joint);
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
    findNeighbors(findTriangles(mesh, vertices, indices), mesh);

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

  SmoothedSkin makeSmoothedSkin(const SmoothingMesh& mesh,
                                const std::span<const Vertex> vertices,
                                const std::span<const SkinVertex> skin,
                                const uint32_t passes)
  {
    requireCount(vertices.size() == mesh.points.size() && skin.size() == mesh.points.size(),
                 "makeSmoothedSkin: these are not the mesh's vertices");

    std::vector<Shares> shares;
    shares.reserve(mesh.vertices.size());

    for (const uint32_t vertex : mesh.vertices)
    {
      shares.push_back(sharesOf(vertices[vertex].pos, skin[vertex]));
    }

    std::vector<Shares> next = shares;

    for (uint32_t pass = 0; pass < passes; ++pass)
    {
      passShares(mesh, shares, next);
      std::swap(shares, next);
    }

    SmoothedSkin smoothed;
    std::vector<uint32_t> smoothedPoints(mesh.vertices.size(), s_notSmoothed);

    for (size_t point = 0; point < shares.size(); ++point)
    {
      const uint32_t vertex = mesh.vertices[point];
      dropSmallShares(shares[point]);

      if (mesh.firstNeighbors[point] < mesh.firstNeighbors[point + 1] && !isLeftAlone(shares[point], skin[vertex]))
      {
        smoothedPoints[point] = static_cast<uint32_t>(smoothed.points.size());
        addSmoothedPoint(shares[point], vertices[vertex].pos, smoothed);
      }
    }

    smoothed.points.push_back({ .firstPart = static_cast<uint32_t>(smoothed.parts.size()) });
    smoothed.vertices.reserve(mesh.points.size());

    for (const uint32_t point : mesh.points)
    {
      smoothed.vertices.push_back(smoothedPoints[point]);
    }

    return smoothed;
  }

} // namespace vke
