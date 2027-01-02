#include "RigSmoothing.h"
#include "RigDefects.h"
#include <glm/geometric.hpp>
#include <glm/mat3x3.hpp>
#include <glm/vec3.hpp>
#include <glm/vec4.hpp>
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <limits>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace vke {

  namespace {

    using PointTriangle = std::array<uint32_t, 3>;
    using SkinWords = std::array<uint32_t, 4>;

    // How far apart the copies of one position may be, as a share of the largest coordinate: what rounding does to them
    // where each is worked out by itself, as at both ends of a turn around a tube
    constexpr double s_sharedDistance = 4.0 * std::numeric_limits<float>::epsilon();

    // And at most this share of a usual edge, so that no detail goes where a mesh is far from its origin
    constexpr double s_sharedEdge = 0.1;

    // Smaller shares are dropped between passes, or every joint of a fine mesh would get to every point
    constexpr float s_leastPassedShare = 1e-6f;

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

    // The median length of the edges that have one; 0 without any
    [[nodiscard]] double findUsualEdge(const std::span<const Vertex> vertices,
                                       const std::span<const uint32_t> indices)
    {
      std::vector<double> lengths;
      lengths.reserve(indices.size());

      for (size_t i = 0; i < indices.size(); ++i)
      {
        const glm::dvec3 from(vertices[indices[i]].pos);
        const glm::dvec3 to(vertices[indices[i - i % 3 + (i + 1) % 3]].pos);

        if (const double length = glm::length(to - from); std::isfinite(length) && length > 0.0)
        {
          lengths.push_back(length);
        }
      }

      if (lengths.empty())
      {
        return 0.0;
      }

      const auto middle = lengths.begin() + static_cast<std::ptrdiff_t>(lengths.size() / 2);
      std::nth_element(lengths.begin(), middle, lengths.end());

      return *middle;
    }

    // How far apart the copies of a position may be
    [[nodiscard]] double findSharedDistance(const std::span<const Vertex> vertices,
                                            const std::span<const uint32_t> indices)
    {
      double largest = 0.0;

      for (const uint32_t index : indices)
      {
        if (const glm::dvec3 position(vertices[index].pos); isFinite(vertices[index].pos))
        {
          largest = std::max({ largest, std::abs(position.x), std::abs(position.y), std::abs(position.z) });
        }
      }

      return std::min(s_sharedDistance * largest, s_sharedEdge * findUsualEdge(vertices, indices));
    }

    // Finds the point that a position is a copy of, in a grid of cells several times as wide as copies are apart
    class PointGrid {
    public:
      PointGrid(const double distance,
                const size_t count)
        : m_distance(distance),
          m_cell(distance > 0.0 ? 4.0 * distance : 1.0)
      {
        m_points.reserve(count);
      }

      [[nodiscard]] std::optional<uint32_t> find(const glm::dvec3 position,
                                                 const SkinWords& skin) const
      {
        const auto [first, end] = m_points.equal_range(keyOf(position, skin));

        for (auto known = first; known != end; ++known)
        {
          if (glm::length(known->second.position - position) <= m_distance)
          {
            return known->second.point;
          }
        }

        return std::nullopt;
      }

      // In every cell that one of its copies could be in
      void add(const glm::dvec3 position,
               const SkinWords& skin,
               const uint32_t point)
      {
        std::array<PointKey, 8> keys {};

        for (uint32_t corner = 0; corner < 8; ++corner)
        {
          const glm::dvec3 side((corner & 1u) != 0 ? 1.0 : -1.0, (corner & 2u) != 0 ? 1.0 : -1.0,
                                (corner & 4u) != 0 ? 1.0 : -1.0);
          keys[corner] = keyOf(position + side * m_distance, skin);

          if (std::find(keys.begin(), keys.begin() + corner, keys[corner]) == keys.begin() + corner)
          {
            m_points.emplace(keys[corner], Known { .position = position, .point = point });
          }
        }
      }

    private:
      struct Known {
        glm::dvec3 position { 0.0 };
        uint32_t point = 0;
      };

      double m_distance;
      double m_cell;
      std::unordered_multimap<PointKey, Known, PointHash> m_points;

      // Cells far out may come to the same key, as the distance is compared too
      [[nodiscard]] uint32_t cellOf(const double coordinate) const
      {
        constexpr double most = 1e18;

        return static_cast<uint32_t>(std::llround(std::clamp(coordinate / m_cell, -most, most)));
      }

      [[nodiscard]] PointKey keyOf(const glm::dvec3 position,
                                   const SkinWords& skin) const
      {
        return { cellOf(position.x), cellOf(position.y), cellOf(position.z), skin[0], skin[1], skin[2], skin[3] };
      }
    };

    void findPoints(const std::span<const Vertex> vertices,
                    const std::span<const SkinVertex> skin,
                    const std::span<const uint32_t> indices,
                    SmoothingMesh& mesh)
    {
      PointGrid grid(findSharedDistance(vertices, indices), vertices.size());
      mesh.points.reserve(vertices.size());

      for (size_t i = 0; i < vertices.size(); ++i)
      {
        const glm::dvec3 position(vertices[i].pos);
        const auto words = std::bit_cast<SkinWords>(skin[i]);
        const bool finite = isFinite(vertices[i].pos);

        if (const auto known = finite ? grid.find(position, words) : std::nullopt)
        {
          mesh.points.push_back(*known);
          continue;
        }

        const auto point = static_cast<uint32_t>(mesh.vertices.size());
        mesh.points.push_back(point);
        mesh.vertices.push_back(static_cast<uint32_t>(i));

        if (finite)
        {
          grid.add(position, words, point);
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

    // Puts the largest first and gives it what those below the least have, so that the point stays where it is at rest
    void dropSmallShares(Shares& shares,
                         const float least)
    {
      if (shares.size() < 2)
      {
        return;
      }

      std::swap(shares.front(), *std::ranges::max_element(shares, {}, &Share::weight));

      for (size_t i = 1; i < shares.size();)
      {
        if (shares[i].weight >= least)
        {
          ++i;
          continue;
        }

        shares.front().weight += shares[i].weight;
        shares.front().position += shares[i].position;
        shares[i] = shares.back();
        shares.pop_back();
      }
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

        dropSmallShares(to[point], s_leastPassedShare);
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
    findPoints(vertices, skin, indices, mesh);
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

  void growJointBounds(const std::span<const SmoothedPart> parts,
                       const std::span<SkinJoint> joints)
  {
    for (const SmoothedPart& part : parts)
    {
      if (part.weight > 0)
      {
        const float weight = static_cast<float>(part.weight) / static_cast<float>(s_skinWeightOne);
        SkinJoint& joint = joints[part.joint];
        joint.bounds.expand(glm::vec3(joint.inverseBind * glm::vec4(part.position / weight, 1.0f)));
      }
    }
  }

  float measureSmoothingMargin(const std::span<const SkinJoint> joints,
                               const std::span<const BoneTransform> modelSpace,
                               const float largestOffset,
                               const std::span<const float> shapeLengths,
                               const std::span<const float> shapeWeights)
  {
    float length = largestOffset;

    for (size_t i = 0; i < shapeLengths.size(); ++i)
    {
      length += shapeLengths[i] * std::abs(shapeWeights[i]);
    }

    float scale = 0.0f;

    for (const SkinJoint& joint : joints)
    {
      const glm::mat3 inverseBind(joint.inverseBind);
      const float bindScale = std::max({ glm::length(inverseBind[0]), glm::length(inverseBind[1]),
                                         glm::length(inverseBind[2]) });
      scale = std::max(scale, bindScale * std::abs(modelSpace[joint.bone].scale));
    }

    return length * scale;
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
      dropSmallShares(shares[point], s_leastSmoothedShare);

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

  SmoothedSkin smoothSkin(const RigSkin& skin,
                          std::vector<std::string>* const warnings)
  {
    if (skin.smoothingReach == 0.0f)
    {
      return {};
    }

    const std::span<const Vertex> vertices = skin.geometry->vertices;
    const SmoothingMesh mesh = makeSmoothingMesh(vertices, skin.vertices, skin.geometry->indices);
    const uint32_t passes = countSmoothingPasses(measureSmoothingStep(mesh, vertices), skin.smoothingReach);

    if (passes == 0)
    {
      return {};
    }

    if (warnings)
    {
      describeSplitShells(mesh, skin, *warnings);
    }

    SmoothedSkin smoothed = makeSmoothedSkin(mesh, vertices, skin.vertices, passes);

    return smoothed.parts.empty() ? SmoothedSkin {} : std::move(smoothed);
  }

} // namespace vke
