#include "ModelLod.h"
#include "VertexSnap.h"
#include "utilities/Hash64.h"
#include "utilities/JobPool.h"
#include <glm/vec3.hpp>
#include <meshoptimizer.h>
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <utility>

namespace vke {

  namespace {

    // Of the steps from a mesh to its levels: another for every change that gives other ones. The simplifier's version,
    // the values below and those of VertexSnap.h count by themselves (modelLodVersion).
    constexpr uint64_t algorithmVersion = 1;

    // A normal's three components, then the texture coordinate's two
    constexpr size_t attributeCount = 5;
    using Attributes = std::array<float, attributeCount>;

    // What a unit of each attribute weighs against a distance of the mesh's size (meshopt_simplifyWithAttributes)
    constexpr Attributes attributeWeights { 0.5f, 0.5f, 0.5f, 1.0f, 1.0f };

    // A level keeps at most this share of the previous one's triangles, or it is not worth its memory
    constexpr double maxKeptShare = 0.75;

    // The most a level may stray from the one before, as a share of the mesh's size: past it the shape is gone
    constexpr float maxRelativeError = 0.1f;

    // Vertices this close, as a share of the mesh's size, are at one point: a seam, whose sides must stay together
    constexpr float snapShare = 1.0e-6f;

    // A level has a share of one in this of the triangles of the one before, where that is possible
    constexpr size_t reduction = 2;

    // Sparse, as the later levels use few of the vertices, which makes errors relative to those unless absolute
    constexpr unsigned int simplifyOptions = meshopt_SimplifySparse | meshopt_SimplifyErrorAbsolute;

    [[nodiscard]] bool hasFinitePositions(const std::span<const Vertex> vertices)
    {
      return std::ranges::all_of(vertices, [](const Vertex& vertex) {
        return std::isfinite(vertex.pos.x) && std::isfinite(vertex.pos.y) && std::isfinite(vertex.pos.z);
      });
    }

    [[nodiscard]] float finiteOrZero(const float value)
    {
      return std::isfinite(value) ? value : 0.0f;
    }

    [[nodiscard]] std::vector<Attributes> gatherAttributes(const std::span<const Vertex> vertices)
    {
      std::vector<Attributes> attributes;
      attributes.reserve(vertices.size());

      for (const Vertex& vertex : vertices)
      {
        attributes.push_back({ finiteOrZero(vertex.normal.x), finiteOrZero(vertex.normal.y),
                               finiteOrZero(vertex.normal.z), finiteOrZero(vertex.texCoord.x),
                               finiteOrZero(vertex.texCoord.y) });
      }

      return attributes;
    }

    struct Mesh {
      std::vector<glm::vec3> positions;
      std::vector<Attributes> attributes;
      float size = 0.0f;
    };

    // The mesh with equal vertices as one. Imported files give every triangle its own vertices, which would make each
    // edge a border the simplifier has to keep.
    [[nodiscard]] std::vector<uint32_t> weldIndices(const Mesh& mesh,
                                                    const std::span<const uint32_t> indices)
    {
      const std::array<meshopt_Stream, 2> streams {{
        { mesh.positions.data(), sizeof(glm::vec3), sizeof(glm::vec3) },
        { mesh.attributes.data(), sizeof(Attributes), sizeof(Attributes) }
      }};

      std::vector<uint32_t> welded(indices.size());
      meshopt_generateShadowIndexBufferMulti(welded.data(), indices.data(), indices.size(), mesh.positions.size(),
                                             streams.data(), streams.size());

      return welded;
    }

    // Replaces indices with a level of about half the triangles, and returns how far it strayed from them
    [[nodiscard]] float simplify(const Mesh& mesh,
                                 std::vector<uint32_t>& indices)
    {
      const size_t target = std::max(indices.size() / 3, s_minModelLodTriangles) / reduction * 3;

      std::vector<uint32_t> simplified(indices.size());
      float error = 0.0f;

      const size_t count = meshopt_simplifyWithAttributes(
        simplified.data(), indices.data(), indices.size(), &mesh.positions.front().x, mesh.positions.size(),
        sizeof(glm::vec3), mesh.attributes.front().data(), sizeof(Attributes), attributeWeights.data(), attributeCount,
        nullptr, target, maxRelativeError * mesh.size, simplifyOptions, &error);

      simplified.resize(count);
      indices = std::move(simplified);

      return error;
    }

    // Appends the level, its triangles in an order that reuses transformed vertices
    void appendLevel(const std::span<const uint32_t> indices,
                     const size_t vertexCount,
                     const float error,
                     ModelLods& lods)
    {
      const size_t first = lods.indices.size();
      lods.indices.resize(first + indices.size());

      meshopt_optimizeVertexCache(lods.indices.data() + first, indices.data(), indices.size(), vertexCount);

      lods.levels.push_back({
        .firstIndex = static_cast<uint32_t>(first),
        .indexCount = static_cast<uint32_t>(indices.size()),
        .error = error
      });
    }

    // Appends levels, each made from the one before, until the next is not worth it
    void appendLevels(const Mesh& mesh,
                      std::vector<uint32_t> current,
                      const CancellationToken& cancellation,
                      ModelLods& lods)
    {
      float error = 0.0f;

      while (lods.levels.size() < s_maxModelLods && current.size() / 3 >= s_minModelLodTriangles &&
             !cancellation.isCancelled())
      {
        const auto largestCount = maxKeptShare * static_cast<double>(current.size());

        // Its distance from the mesh is at most the sum of the steps
        error += simplify(mesh, current);

        if (current.empty() || static_cast<double>(current.size()) > largestCount || !std::isfinite(error))
        {
          return;
        }

        appendLevel(current, mesh.positions.size(), error, lods);
      }
    }

  } // namespace

  ModelLods generateModelLods(const std::span<const Vertex> vertices,
                              const std::span<const uint32_t> indices,
                              const CancellationToken& cancellation)
  {
    ModelLods lods;

    if (indices.size() / 3 < s_minModelLodTriangles || cancellation.isCancelled() || !hasFinitePositions(vertices))
    {
      return lods;
    }

    const float size = meshopt_simplifyScale(&vertices.front().pos.x, vertices.size(), sizeof(Vertex));

    // All vertices at one point, or too far apart to measure
    if (!std::isfinite(size) || !std::isnormal(size * snapShare))
    {
      return lods;
    }

    const Mesh mesh {
      .positions = snapPositions(vertices, size * snapShare),
      .attributes = gatherAttributes(vertices),
      .size = size
    };

    appendLevels(mesh, weldIndices(mesh, indices), cancellation, lods);

    return lods;
  }

  uint64_t modelLodVersion()
  {
    Hash64 hash;
    hash.update(algorithmVersion).update(MESHOPTIMIZER_VERSION).update(s_maxModelLods).update(s_minModelLodTriangles);

    for (const float weight : attributeWeights)
    {
      hash.update(std::bit_cast<uint32_t>(weight));
    }

    return hash.update(std::bit_cast<uint64_t>(maxKeptShare))
      .update(std::bit_cast<uint32_t>(maxRelativeError))
      .update(std::bit_cast<uint32_t>(snapShare))
      .update(std::bit_cast<uint64_t>(s_snapCellReaches))
      .update(reduction)
      .update(simplifyOptions)
      .digest();
  }

} // namespace vke
