#include "RigDefects.h"
#include "RiggedModelFile.h"
#include "RigSmoothing.h"
#include "components/pipelines/implementations/vertexInputs/Vertex.h"
#include <assimp/mesh.h>
#include <glm/common.hpp>
#include <glm/geometric.hpp>
#include <glm/vec3.hpp>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <span>
#include <string>
#include <tuple>
#include <vector>

namespace {

  // How far weights may be from adding up to 1, and from each other, before it counts. Above what rounding four weights
  // to 8 bits does.
  constexpr double s_weightTolerance = 0.01;
  // The determinant of unit axes below which they count as dependent
  constexpr double s_dependentAxes = 1e-6;
  // How far apart two open edges may be and still look like one surface, as a share of their length
  constexpr double s_splitDistance = 0.1;
  // The cosine of the angle between two surfaces at their open edges from which they are layers, as cloth and its
  // lining, and not one surface that goes on
  constexpr double s_layerCosine = 0.5;

  struct Influence {
    unsigned int joint = 0;
    double weight = 0.0;
  };

  // The joints of every vertex, in the order of the joints and each once
  class VertexWeights {
  public:
    explicit VertexWeights(const aiMesh& mesh)
      : m_first(mesh.mNumVertices + size_t { 1 }), m_counts(mesh.mNumVertices), m_sums(mesh.mNumVertices)
    {
      forEachWeight(mesh, [this](unsigned int, const aiVertexWeight& weight) {
        ++m_first[weight.mVertexId + size_t { 1 }];
      });

      for (size_t i = 1; i < m_first.size(); ++i)
      {
        m_first[i] += m_first[i - 1];
      }

      m_influences.resize(m_first.back());

      forEachWeight(mesh, [this](const unsigned int joint, const aiVertexWeight& weight) {
        add(weight.mVertexId, joint, weight.mWeight);
      });
    }

    [[nodiscard]] size_t vertexCount() const
    {
      return m_counts.size();
    }

    [[nodiscard]] std::span<const Influence> of(const size_t vertex) const
    {
      return std::span(m_influences).subspan(m_first[vertex], m_counts[vertex]);
    }

    [[nodiscard]] double sum(const size_t vertex) const
    {
      return m_sums[vertex];
    }

    // How much of the weight the vertices have on different joints, whatever their weights add up to: 0 for the same
    // weights, 1 for no joint in common
    [[nodiscard]] double difference(const size_t a,
                                    const size_t b) const
    {
      const auto left = shares(a);
      const auto right = shares(b);
      double common = 0.0;

      for (size_t i = 0, j = 0; i < left.size() && j < right.size();)
      {
        if (left[i].joint == right[j].joint)
        {
          common += std::min(left[i].weight / total(a), right[j].weight / total(b));
          ++i;
          ++j;
        }
        else if (left[i].joint < right[j].joint)
        {
          ++i;
        }
        else
        {
          ++j;
        }
      }

      return 1.0 - common;
    }

  private:
    // Where each vertex's influences start, and how many it has
    std::vector<size_t> m_first;
    std::vector<size_t> m_counts;
    std::vector<double> m_sums;
    std::vector<Influence> m_influences;

    template <typename Call>
    static void forEachWeight(const aiMesh& mesh,
                              const Call& call)
    {
      for (unsigned int joint = 0; joint < mesh.mNumBones; ++joint)
      {
        const aiBone& bone = *mesh.mBones[joint];

        for (const aiVertexWeight& weight : std::span(bone.mWeights, bone.mNumWeights))
        {
          // Assimp gives a joint without vertices one weight of 0
          if (weight.mVertexId < mesh.mNumVertices && weight.mWeight > 0.0f)
          {
            call(joint, weight);
          }
        }
      }
    }

    void add(const size_t vertex,
             const unsigned int joint,
             const double weight)
    {
      Influence* influences = m_influences.data() + m_first[vertex];
      size_t& count = m_counts[vertex];

      if (count == 0 || influences[count - 1].joint != joint)
      {
        influences[count++].joint = joint;
      }

      influences[count - 1].weight += weight;
      m_sums[vertex] += weight;
    }

    // A vertex without joints follows the first
    [[nodiscard]] std::span<const Influence> shares(const size_t vertex) const
    {
      static constexpr Influence first { .joint = 0, .weight = 1.0 };
      return m_counts[vertex] > 0 ? of(vertex) : std::span(&first, 1);
    }

    [[nodiscard]] double total(const size_t vertex) const
    {
      return m_counts[vertex] > 0 ? m_sums[vertex] : 1.0;
    }
  };

  [[nodiscard]] size_t countCrowdedVertices(const VertexWeights& weights)
  {
    size_t count = 0;

    for (size_t i = 0; i < weights.vertexCount(); ++i)
    {
      count += weights.of(i).size() > vke::s_skinInfluences ? 1 : 0;
    }

    return count;
  }

  [[nodiscard]] size_t countUnnormalizedVertices(const VertexWeights& weights)
  {
    size_t count = 0;

    for (size_t i = 0; i < weights.vertexCount(); ++i)
    {
      // Written so that a sum that is not finite counts
      const bool normalized = std::abs(weights.sum(i) - 1.0) <= s_weightTolerance;
      count += !weights.of(i).empty() && !normalized ? 1 : 0;
    }

    return count;
  }

  // The vertices by where they are, without those that are nowhere, which could not be ordered
  [[nodiscard]] std::vector<unsigned int> sortByPosition(const aiMesh& mesh)
  {
    std::vector<unsigned int> order;
    order.reserve(mesh.mNumVertices);

    for (unsigned int i = 0; i < mesh.mNumVertices; ++i)
    {
      const aiVector3D& p = mesh.mVertices[i];

      if (std::isfinite(p.x) && std::isfinite(p.y) && std::isfinite(p.z))
      {
        order.push_back(i);
      }
    }

    std::ranges::sort(order, {}, [&mesh](const unsigned int i) {
      const aiVector3D& p = mesh.mVertices[i];
      return std::tuple(p.x, p.y, p.z);
    });

    return order;
  }

  // Exporters write a split vertex's position once for each side, so the copies are exactly equal
  [[nodiscard]] bool isSamePlace(const aiVector3D& a,
                                 const aiVector3D& b)
  {
    return a.x == b.x && a.y == b.y && a.z == b.z;
  }

  [[nodiscard]] size_t countTornPlaces(const aiMesh& mesh,
                                       const VertexWeights& weights)
  {
    const std::vector<unsigned int> order = sortByPosition(mesh);
    size_t count = 0;

    for (size_t first = 0; first < order.size();)
    {
      size_t next = first + 1;
      bool torn = false;

      for (; next < order.size() && isSamePlace(mesh.mVertices[order[first]], mesh.mVertices[order[next]]); ++next)
      {
        torn = torn || weights.difference(order[first], order[next]) > s_weightTolerance;
      }

      count += torn ? 1 : 0;
      first = next;
    }

    return count;
  }

  [[nodiscard]] size_t countBridgingTriangles(const aiMesh& mesh,
                                              const VertexWeights& weights)
  {
    const auto apart = [&weights](const unsigned int a, const unsigned int b) {
      return weights.difference(a, b) >= 1.0 - s_weightTolerance;
    };

    return static_cast<size_t>(std::ranges::count_if(std::span(mesh.mFaces, mesh.mNumFaces), [&](const aiFace& face) {
      return face.mNumIndices == 3 && (apart(face.mIndices[0], face.mIndices[1]) ||
                                       apart(face.mIndices[1], face.mIndices[2]) ||
                                       apart(face.mIndices[2], face.mIndices[0]));
    }));
  }

  // Whether the matrix leaves a volume none, whatever its scale
  [[nodiscard]] bool flattens(const aiMatrix4x4& m)
  {
    const double x = std::hypot(m.a1, m.b1, m.c1);
    const double y = std::hypot(m.a2, m.b2, m.c2);
    const double z = std::hypot(m.a3, m.b3, m.c3);
    const double determinant =
      double { m.a1 } * (double { m.b2 } * m.c3 - double { m.b3 } * m.c2) -
      double { m.a2 } * (double { m.b1 } * m.c3 - double { m.b3 } * m.c1) +
      double { m.a3 } * (double { m.b1 } * m.c2 - double { m.b2 } * m.c1);

    return std::abs(determinant) <= s_dependentAxes * x * y * z;
  }

  void describeFlatJoints(const aiMesh& mesh,
                          const std::string& name,
                          std::vector<std::string>& warnings)
  {
    const auto isFlat = [](const aiBone* joint) {
      // Joints that move nothing do no harm
      const bool moves = std::ranges::any_of(std::span(joint->mWeights, joint->mNumWeights),
                                             [](const aiVertexWeight& weight) { return weight.mWeight > 0.0f; });
      return moves && flattens(joint->mOffsetMatrix);
    };

    const std::span joints(mesh.mBones, mesh.mNumBones);
    const auto first = std::ranges::find_if(joints, isFlat);

    if (first != joints.end())
    {
      warnings.push_back(name + std::to_string(std::count_if(first, joints.end(), isFlat)) +
                         " joints have an inverse bind matrix that flattens what they move, the first \"" +
                         (*first)->mName.C_Str() + "\"");
    }
  }

  constexpr uint32_t s_noShell = std::numeric_limits<uint32_t>::max();

  // The shell of every point: those that edges join, however far
  [[nodiscard]] std::vector<uint32_t> findShells(const vke::SmoothingMesh& mesh)
  {
    std::vector<uint32_t> shells(mesh.vertices.size(), s_noShell);
    std::vector<uint32_t> open;

    for (uint32_t first = 0; first < shells.size(); ++first)
    {
      if (shells[first] != s_noShell)
      {
        continue;
      }

      shells[first] = first;
      open.push_back(first);

      while (!open.empty())
      {
        const uint32_t point = open.back();
        open.pop_back();

        for (uint32_t i = mesh.firstNeighbors[point]; i < mesh.firstNeighbors[point + 1]; ++i)
        {
          if (const uint32_t neighbor = mesh.neighbors[i]; shells[neighbor] == s_noShell)
          {
            shells[neighbor] = first;
            open.push_back(neighbor);
          }
        }
      }
    }

    return shells;
  }

  // An edge with the surface on one side only
  struct BorderEdge {
    uint32_t a = 0;
    uint32_t b = 0;
    double length = 0.0;
    // The way from the edge into its triangle, of length 1, or 0 where that has no area
    glm::dvec3 inward { 0.0 };
  };

  [[nodiscard]] glm::dvec3 positionOf(const vke::SmoothingMesh& mesh,
                                      const vke::RigSkin& skin,
                                      const uint32_t point)
  {
    return glm::dvec3(skin.geometry->vertices[mesh.vertices[point]].pos);
  }

  // The ends of an edge and the corner across
  using TriangleEdge = std::array<uint32_t, 3>;

  // Those of every triangle, each once, in order. A flat piece may have a triangle for each of its two sides, which are
  // one here.
  [[nodiscard]] std::vector<TriangleEdge> findTriangleEdges(const vke::SmoothingMesh& mesh,
                                                            const std::vector<uint32_t>& indices)
  {
    const auto hasNeighbors = [&mesh](const uint32_t point) {
      return mesh.firstNeighbors[point] < mesh.firstNeighbors[point + 1];
    };

    std::vector<TriangleEdge> edges;
    edges.reserve(indices.size());

    for (size_t i = 0; i < indices.size(); ++i)
    {
      const uint32_t a = mesh.points[indices[i]];
      const uint32_t b = mesh.points[indices[i - i % 3 + (i + 1) % 3]];
      const uint32_t across = mesh.points[indices[i - i % 3 + (i + 2) % 3]];

      // A point that is not finite has no neighbors
      if (a != b && b != across && across != a && hasNeighbors(a) && hasNeighbors(b) && hasNeighbors(across))
      {
        edges.push_back({ std::min(a, b), std::max(a, b), across });
      }
    }

    std::sort(edges.begin(), edges.end());
    edges.erase(std::unique(edges.begin(), edges.end()), edges.end());

    return edges;
  }

  [[nodiscard]] BorderEdge makeBorderEdge(const vke::SmoothingMesh& mesh,
                                          const vke::RigSkin& skin,
                                          const TriangleEdge& edge)
  {
    const glm::dvec3 a = positionOf(mesh, skin, edge[0]);
    const glm::dvec3 along = positionOf(mesh, skin, edge[1]) - a;
    const glm::dvec3 across = positionOf(mesh, skin, edge[2]) - a;
    const double squared = glm::dot(along, along);
    const glm::dvec3 inward = squared > 0.0 ? across - along * (glm::dot(across, along) / squared) : across;
    const double height = glm::length(inward);

    return { .a = edge[0], .b = edge[1], .length = std::sqrt(squared),
             .inward = height > 0.0 ? inward / height : glm::dvec3(0.0) };
  }

  [[nodiscard]] std::vector<BorderEdge> findBorders(const vke::SmoothingMesh& mesh,
                                                    const vke::RigSkin& skin)
  {
    const std::vector<TriangleEdge> edges = findTriangleEdges(mesh, skin.geometry->indices);
    std::vector<BorderEdge> borders;

    for (size_t first = 0; first < edges.size();)
    {
      size_t next = first + 1;

      while (next < edges.size() && edges[next][0] == edges[first][0] && edges[next][1] == edges[first][1])
      {
        ++next;
      }

      if (next == first + 1)
      {
        borders.push_back(makeBorderEdge(mesh, skin, edges[first]));
      }

      first = next;
    }

    return borders;
  }

  [[nodiscard]] double findUsualLength(const std::vector<BorderEdge>& borders)
  {
    std::vector<double> lengths;
    lengths.reserve(borders.size());

    for (const BorderEdge& edge : borders)
    {
      lengths.push_back(edge.length);
    }

    const auto middle = lengths.begin() + static_cast<std::ptrdiff_t>(lengths.size() / 2);
    std::nth_element(lengths.begin(), middle, lengths.end());

    return *middle;
  }

  [[nodiscard]] double distanceToEdge(const glm::dvec3 position,
                                      const glm::dvec3 a,
                                      const glm::dvec3 b)
  {
    const glm::dvec3 along = b - a;
    const double squared = glm::dot(along, along);
    const double at = squared > 0.0 ? std::clamp(glm::dot(position - a, along) / squared, 0.0, 1.0) : 0.0;

    return glm::length(position - (a + at * along));
  }

  // Finds which shells have an open edge near a point, in a grid of cells narrower than edges are long
  class BorderSearch {
  public:
    BorderSearch(const vke::SmoothingMesh& mesh,
                 const vke::RigSkin& skin,
                 const std::vector<BorderEdge>& borders,
                 const double usualLength)
      : m_mesh(mesh), m_skin(skin), m_borders(borders), m_shells(findShells(mesh))
    {
      double sum = 0.0;

      for (const BorderEdge& edge : borders)
      {
        sum += edge.length;
      }

      // No less than the mean, so that there are only a few samples for each edge, however long some are
      if (const double width = std::max(usualLength, sum / static_cast<double>(borders.size())); width > 0.0)
      {
        m_cell = s_cellShare * width;
      }

      for (uint32_t i = 0; i < borders.size(); ++i)
      {
        addSamples(i);
      }

      std::ranges::sort(m_samples, {}, &Sample::cell);
    }

    // The other shells that go on from the edge within the distance of the point, one of its ends, and share a bone with
    // it there, in order. The distance is at most s_splitDistance of the usual length.
    void findOthers(const BorderEdge& from,
                    const uint32_t point,
                    const double distance,
                    std::vector<uint32_t>& shells) const
    {
      shells.clear();

      const glm::dvec3 position = positionOf(m_mesh, m_skin, point);
      const Cell cell = cellOf(position);

      for (int64_t x = cell[0] - 1; x <= cell[0] + 1; ++x)
      {
        for (int64_t y = cell[1] - 1; y <= cell[1] + 1; ++y)
        {
          const Cell last { x, y, cell[2] + 1 };
          auto sample = std::ranges::lower_bound(m_samples, Cell { x, y, cell[2] - 1 }, {}, &Sample::cell);

          for (; sample != m_samples.end() && sample->cell <= last; ++sample)
          {
            if (const BorderEdge& edge = m_borders[sample->edge];
                glm::dot(from.inward, edge.inward) < s_layerCosine && isOtherNear(point, position, distance, edge))
            {
              shells.push_back(m_shells[edge.a]);
            }
          }
        }
      }

      std::sort(shells.begin(), shells.end());
    }

  private:
    using Cell = std::array<int64_t, 3>;

    // Of the usual length. Small, as a search looks at all that is in 27 cells, but at least twice the distance.
    static constexpr double s_cellShare = 0.25;
    static_assert(s_cellShare >= 2.0 * s_splitDistance);

    // A place on an edge. They are at most a cell apart, so one of an edge near a point is in a cell next to the
    // point's.
    struct Sample {
      Cell cell {};
      uint32_t edge = 0;
    };

    const vke::SmoothingMesh& m_mesh;
    const vke::RigSkin& m_skin;
    const std::vector<BorderEdge>& m_borders;
    std::vector<uint32_t> m_shells;
    double m_cell = 1.0;
    std::vector<Sample> m_samples;

    // Cells far out may be the same one, as the distance is compared too
    [[nodiscard]] Cell cellOf(const glm::dvec3 position) const
    {
      constexpr double most = 1e18;
      const glm::dvec3 cell = glm::clamp(glm::floor(position / m_cell), -most, most);

      return { static_cast<int64_t>(cell.x), static_cast<int64_t>(cell.y), static_cast<int64_t>(cell.z) };
    }

    void addSamples(const uint32_t edge)
    {
      const glm::dvec3 a = positionOf(m_mesh, m_skin, m_borders[edge].a);
      const glm::dvec3 b = positionOf(m_mesh, m_skin, m_borders[edge].b);
      const auto pieces = static_cast<uint32_t>(std::max(std::ceil(m_borders[edge].length / m_cell), 1.0));

      for (uint32_t i = 0; i <= pieces; ++i)
      {
        const Cell cell = cellOf(a + (b - a) * (static_cast<double>(i) / pieces));

        if (i == 0 || m_samples.back().cell != cell)
        {
          m_samples.push_back({ .cell = cell, .edge = edge });
        }
      }
    }

    [[nodiscard]] bool isOtherNear(const uint32_t point,
                                   const glm::dvec3 position,
                                   const double distance,
                                   const BorderEdge& edge) const
    {
      return m_shells[edge.a] != m_shells[point] &&
             distanceToEdge(position, positionOf(m_mesh, m_skin, edge.a), positionOf(m_mesh, m_skin, edge.b)) <=
               distance &&
             (sharesBone(point, edge.a) || sharesBone(point, edge.b));
    }

    // A bone may be several joints, one for each way that meshes were bound to it
    [[nodiscard]] bool sharesBone(const uint32_t a,
                                  const uint32_t b) const
    {
      const vke::SkinVertex& left = m_skin.vertices[m_mesh.vertices[a]];
      const vke::SkinVertex& right = m_skin.vertices[m_mesh.vertices[b]];

      for (size_t i = 0; i < vke::s_skinInfluences; ++i)
      {
        for (size_t j = 0; j < vke::s_skinInfluences; ++j)
        {
          if (left.weights[i] > 0 && right.weights[j] > 0 &&
              m_skin.joints[left.joints[i]].bone == m_skin.joints[right.joints[j]].bone)
          {
            return true;
          }
        }
      }

      return false;
    }
  };

  // Those with both ends at an open edge of one other shell
  [[nodiscard]] size_t countSplitEdges(const vke::SmoothingMesh& mesh,
                                       const vke::RigSkin& skin)
  {
    const std::vector<BorderEdge> borders = findBorders(mesh, skin);

    if (borders.empty())
    {
      return 0;
    }

    const double usualLength = findUsualLength(borders);
    const BorderSearch search(mesh, skin, borders, usualLength);
    std::vector<uint32_t> atStart;
    std::vector<uint32_t> atEnd;
    size_t count = 0;

    for (const BorderEdge& edge : borders)
    {
      const double distance = s_splitDistance * std::min(edge.length, usualLength);
      search.findOthers(edge, edge.a, distance, atStart);

      if (atStart.empty())
      {
        continue;
      }

      search.findOthers(edge, edge.b, distance, atEnd);

      count += std::ranges::any_of(atStart, [&atEnd](const uint32_t shell) {
        return std::binary_search(atEnd.begin(), atEnd.end(), shell);
      }) ? 1 : 0;
    }

    return count;
  }

} // namespace

namespace vke {

  void describeSkinDefects(const aiMesh& mesh,
                           std::vector<std::string>& warnings)
  {
    const std::string name = "mesh \"" + std::string(mesh.mName.C_Str()) + "\": ";
    const VertexWeights weights(mesh);

    const auto describe = [&name, &warnings](const size_t count, const std::string& defect) {
      if (count > 0)
      {
        warnings.push_back(name + std::to_string(count) + defect);
      }
    };

    const std::string most = std::to_string(s_skinInfluences);

    describe(countCrowdedVertices(weights), " vertices have more than " + most + " joints: a skinned mesh keeps the " +
                                            most + " strongest");
    describe(countUnnormalizedVertices(weights), " vertices have weights that do not add up to 1");
    describe(countTornPlaces(mesh, weights), " places have vertices of different weights, which come apart there as "
                                             "the joints move");
    describe(countBridgingTriangles(mesh, weights), " triangles have corners that share no joint, and stretch or come "
                                                    "off as the joints move");
    describeFlatJoints(mesh, name, warnings);
  }

  void describeSplitShells(const SmoothingMesh& mesh,
                           const RigSkin& skin,
                           std::vector<std::string>& warnings)
  {
    if (const size_t count = countSplitEdges(mesh, skin); count > 0)
    {
      warnings.push_back("the skin: " + std::to_string(count) + " open edges lie along another shell's but share no "
                         "points with them, so smoothing does not join the shells and they come apart as the joints "
                         "move");
    }
  }

} // namespace vke
