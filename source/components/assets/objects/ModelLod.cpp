#include "ModelLod.h"
#include "VertexSnap.h"
#include "utilities/Hash64.h"
#include "utilities/JobPool.h"
#include <glm/geometric.hpp>
#include <glm/vec2.hpp>
#include <glm/vec3.hpp>
#include <meshoptimizer.h>
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <iterator>
#include <utility>

namespace vke {

  namespace {

    // Of the steps from a mesh to its levels: another for every change that gives other ones. The simplifier's version,
    // the values below and those of VertexSnap.h count by themselves (modelLodVersion).
    constexpr uint64_t algorithmVersion = 1;

    // A normal's three components, then the texture coordinate's two, then the three of its place in each pose
    constexpr size_t attributeCount = 5;
    constexpr size_t maxAttributeCount = attributeCount + 3 * s_maxLodPoses;

    // What a unit of each attribute weighs against a distance of the mesh's size (meshopt_simplifyWithAttributes)
    constexpr std::array<float, attributeCount> attributeWeights { 0.5f, 0.5f, 0.5f, 1.0f, 1.0f };

    // What a distance in a pose weighs against one at rest: less than 1, as what one pose shows of a bend others do too
    constexpr float poseWeight = 0.7f;

    // In shares of the mesh's size, for a mesh of triangles without an area
    constexpr float leastArea = 1.0e-10f;

    // About as many triangles meet at a vertex
    constexpr float vertexTriangles = 6.0f;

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

    struct Mesh {
      std::vector<glm::vec3> positions;
      // So many for each vertex
      std::vector<float> attributes;
      size_t attributeCount = 0;
      float size = 0.0f;
    };

    // Places in poses are in shares of the mesh's size
    void gatherAttributes(const std::span<const Vertex> vertices,
                          const LodPoses& poses,
                          Mesh& mesh)
    {
      const size_t poseCount = std::min(poses.size(), s_maxLodPoses);
      mesh.attributeCount = attributeCount + 3 * poseCount;
      mesh.attributes.reserve(vertices.size() * mesh.attributeCount);

      for (size_t i = 0; i < vertices.size(); ++i)
      {
        const glm::vec3 normal = vertices[i].normal;
        const glm::vec2 texCoord = vertices[i].texCoord;

        for (const float value : { normal.x, normal.y, normal.z, texCoord.x, texCoord.y })
        {
          mesh.attributes.push_back(finiteOrZero(value));
        }

        for (size_t pose = 0; pose < poseCount; ++pose)
        {
          const glm::vec3 posed = poses[pose][i] / mesh.size;
          mesh.attributes.insert(mesh.attributes.end(),
                                 { finiteOrZero(posed.x), finiteOrZero(posed.y), finiteOrZero(posed.z) });
        }
      }
    }

    // Of the triangles half are smaller, by area in shares of the mesh's size
    [[nodiscard]] float medianArea(const Mesh& mesh,
                                   const std::span<const uint32_t> indices)
    {
      std::vector<float> areas;
      areas.reserve(indices.size() / 3);

      for (size_t i = 0; i < indices.size(); i += 3)
      {
        const glm::vec3 corner = mesh.positions[indices[i]];
        const glm::vec3 normal = glm::cross((mesh.positions[indices[i + 1]] - corner) / mesh.size,
                                            (mesh.positions[indices[i + 2]] - corner) / mesh.size);
        areas.push_back(0.5f * glm::length(normal));
      }

      const auto middle = areas.begin() + static_cast<std::ptrdiff_t>(areas.size() / 2);
      std::ranges::nth_element(areas, middle);

      return *middle;
    }

    // The simplifier takes an attribute's difference times the root of the area of the triangles around the vertex.
    // A difference of places is a distance without that.
    [[nodiscard]] std::array<float, maxAttributeCount> weighAttributes(const Mesh& mesh,
                                                                       const std::span<const uint32_t> indices)
    {
      std::array<float, maxAttributeCount> weights {};
      std::ranges::copy(attributeWeights, weights.begin());

      if (mesh.attributeCount > attributeCount)
      {
        std::fill(weights.begin() + attributeCount, weights.end(),
                  poseWeight / std::sqrt(std::max(vertexTriangles * medianArea(mesh, indices), leastArea)));
      }

      return weights;
    }

    // The mesh with equal vertices as one. Imported files give every triangle its own vertices, which would make each
    // edge a border the simplifier has to keep.
    [[nodiscard]] std::vector<uint32_t> weldIndices(const Mesh& mesh,
                                                    const std::span<const uint32_t> indices)
    {
      const std::array<meshopt_Stream, 2> streams {{
        { mesh.positions.data(), sizeof(glm::vec3), sizeof(glm::vec3) },
        { mesh.attributes.data(), mesh.attributeCount * sizeof(float), mesh.attributeCount * sizeof(float) }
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
      const std::array<float, maxAttributeCount> weights = weighAttributes(mesh, indices);

      const size_t target = std::max(indices.size() / 3, s_minModelLodTriangles) / reduction * 3;

      std::vector<uint32_t> simplified(indices.size());
      float error = 0.0f;

      const size_t count = meshopt_simplifyWithAttributes(
        simplified.data(), indices.data(), indices.size(), &mesh.positions.front().x, mesh.positions.size(),
        sizeof(glm::vec3), mesh.attributes.data(), mesh.attributeCount * sizeof(float), weights.data(),
        mesh.attributeCount, nullptr, target, maxRelativeError * mesh.size, simplifyOptions, &error);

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
                              const CancellationToken& cancellation,
                              const LodPoses& poses)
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

    Mesh mesh { .positions = snapPositions(vertices, size * snapShare), .size = size };
    gatherAttributes(vertices, poses, mesh);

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

    return hash.update(std::bit_cast<uint32_t>(poseWeight))
      .update(std::bit_cast<uint32_t>(leastArea))
      .update(std::bit_cast<uint32_t>(vertexTriangles))
      .update(std::bit_cast<uint64_t>(maxKeptShare))
      .update(std::bit_cast<uint32_t>(maxRelativeError))
      .update(std::bit_cast<uint32_t>(snapShare))
      .update(std::bit_cast<uint64_t>(s_snapCellReaches))
      .update(reduction)
      .update(simplifyOptions)
      .digest();
  }

} // namespace vke
