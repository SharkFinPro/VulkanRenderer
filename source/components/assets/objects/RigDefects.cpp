#include "RigDefects.h"
#include "RiggedModelFile.h"
#include <assimp/mesh.h>
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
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

} // namespace vke
