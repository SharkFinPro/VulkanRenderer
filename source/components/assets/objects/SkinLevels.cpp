#include "SkinLevels.h"
#include "PackedModelCache.h"
#include "RigPose.h"
#include "RigShapes.h"
#include "RigSkin.h"
#include <glm/gtc/quaternion.hpp>
#include <glm/trigonometric.hpp>
#include <glm/vec4.hpp>
#include <cstddef>
#include <memory>
#include <span>
#include <utility>

namespace vke {

  namespace {

    // One pose for each axis
    constexpr size_t s_bendCount = 3;
    static_assert(2 * s_bendCount <= s_maxLodPoses);

    // How far every joint bends, as far as most do in use: what bends more strays more
    constexpr float s_bendDegrees = 60.0f;

    // The matrix of each of the skin's joints with every bone turned about the axis
    [[nodiscard]] std::vector<glm::mat4> bendJoints(const std::span<const RigBone> bones,
                                                    const RigSkin& skin,
                                                    const size_t axis)
    {
      glm::vec3 direction { 0.0f };
      direction[static_cast<glm::length_t>(axis)] = 1.0f;
      const glm::quat turn = glm::angleAxis(glm::radians(s_bendDegrees), direction);

      std::vector<BoneTransform> pose;
      pose.reserve(bones.size());

      for (const RigBone& bone : bones)
      {
        pose.push_back(turnFromRest(bone.rest, turn));
      }

      resolveModelPose(bones, pose, pose);

      std::vector<glm::mat4> matrices(skin.joints.size());
      resolveSkinMatrices(skin.joints, pose, matrices);

      return matrices;
    }

    // Every third shape key, other ones for each pose
    [[nodiscard]] std::vector<float> weighShapes(const RigSkin& skin,
                                                 const size_t pose)
    {
      std::vector<float> weights(skin.shapes.shapes.size());

      for (size_t shape = pose; shape < weights.size(); shape += s_bendCount)
      {
        weights[shape] = 1.0f;
      }

      return weights;
    }

    // As the skinning shader, but that what smoothing took from the shape is blended and not turned
    [[nodiscard]] glm::vec3 smoothPosition(const SmoothedSkin& smoothed,
                                           const uint32_t point,
                                           const glm::vec3 shape,
                                           const std::span<const glm::mat4> matrices)
    {
      const SmoothedPoint& first = smoothed.points[point];
      const std::span parts = std::span(smoothed.parts).subspan(first.firstPart,
                                                               smoothed.points[point + 1].firstPart - first.firstPart);
      glm::vec3 position { 0.0f };

      for (const SmoothedPart& part : parts)
      {
        const float weight = static_cast<float>(part.weight) / static_cast<float>(s_skinWeightOne);
        const glm::vec3 place = part.position + weight * (first.offset + shape);
        position += glm::vec3(matrices[part.joint] * glm::vec4(place, weight));
      }

      return position;
    }

    // Appends where the vertices are in the pose
    void appendPoses(const RigSkin& skin,
                     const SmoothedSkin& smoothed,
                     const std::span<const glm::mat4> matrices,
                     const std::span<const float> shapeWeights,
                     LodPoses& poses)
    {
      const std::vector<Vertex>& vertices = skin.geometry->vertices;
      std::vector<glm::vec3> posed;
      std::vector<glm::vec3> smoothPosed;

      for (size_t i = 0; i < vertices.size(); ++i)
      {
        const Vertex shaped = shapeVertex(vertices[i], i, skin.shapes, shapeWeights);
        posed.push_back(skinVertex(shaped, skin.vertices[i], matrices).pos);

        if (!smoothed.vertices.empty())
        {
          const uint32_t point = smoothed.vertices[i];
          smoothPosed.push_back(point == s_notSmoothed
            ? posed.back()
            : smoothPosition(smoothed, point, shaped.pos - vertices[i].pos, matrices));
        }
      }

      poses.push_back(std::move(posed));

      if (!smoothPosed.empty())
      {
        poses.push_back(std::move(smoothPosed));
      }
    }

    // originals has the number each vertex had
    template <typename T>
    [[nodiscard]] std::vector<T> inOrder(const std::vector<T>& values,
                                         const std::span<const uint32_t> originals)
    {
      std::vector<T> ordered;
      ordered.reserve(originals.size());

      for (const uint32_t original : originals)
      {
        ordered.push_back(values[original]);
      }

      return ordered;
    }

    void orderShapes(SkinShapes& shapes,
                     const std::span<const uint32_t> originals)
    {
      if (shapes.firstDeltas.empty())
      {
        return;
      }

      std::vector<uint32_t> firstDeltas;
      std::vector<ShapeDelta> deltas;
      firstDeltas.reserve(shapes.firstDeltas.size());
      deltas.reserve(shapes.deltas.size());

      for (const uint32_t original : originals)
      {
        firstDeltas.push_back(static_cast<uint32_t>(deltas.size()));
        deltas.insert(deltas.end(), shapes.deltas.begin() + shapes.firstDeltas[original],
                      shapes.deltas.begin() + shapes.firstDeltas[original + 1]);
      }

      firstDeltas.push_back(static_cast<uint32_t>(deltas.size()));

      shapes.firstDeltas = std::move(firstDeltas);
      shapes.deltas = std::move(deltas);
    }

  } // namespace

  LodPoses makeSkinLodPoses(const std::span<const RigBone> bones,
                            const RigSkin& skin,
                            const SmoothedSkin& smoothed)
  {
    LodPoses poses;

    for (size_t pose = 0; pose < s_bendCount; ++pose)
    {
      appendPoses(skin, smoothed, bendJoints(bones, skin, pose), weighShapes(skin, pose), poses);
    }

    return poses;
  }

  SkinLevels orderSkinByLevels(RigSkin& skin,
                               std::vector<uint32_t>& smoothedVertices,
                               const ModelLods& lods)
  {
    const ModelGeometry& geometry = *skin.geometry;
    SkinLevels made { .levels = describeLevels(geometry.vertices.size(), geometry.indices, lods) };

    if (lods.levels.empty())
    {
      made.indices = geometry.indices;

      return made;
    }

    PackedModel packed = packModel(geometry.vertices, geometry.indices, lods, 0);

    skin.vertices = inOrder(skin.vertices, packed.modelVertices);

    if (!smoothedVertices.empty())
    {
      smoothedVertices = inOrder(smoothedVertices, packed.modelVertices);
    }

    orderShapes(skin.shapes, packed.modelVertices);

    skin.geometry = std::make_shared<const ModelGeometry>(ModelGeometry {
      .vertices = std::move(packed.vertices),
      .indices = { packed.indices.begin() + firstPackedIndex(made.levels, 0), packed.indices.end() }
    });
    made.indices = std::move(packed.indices);

    return made;
  }

} // namespace vke
