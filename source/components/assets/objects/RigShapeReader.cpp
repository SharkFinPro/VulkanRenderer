#include "RigShapeReader.h"
#include "RigMatrix.h"
#include <assimp/scene.h>
#include <glm/common.hpp>
#include <glm/geometric.hpp>
#include <glm/mat3x3.hpp>
#include <glm/vec3.hpp>
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <stdexcept>
#include <utility>

namespace vke {

  namespace {

    // How far a target has the vertex from where the mesh has it; nowhere if the target leaves the values out
    [[nodiscard]] glm::dvec3 readDelta(const aiVector3D* target,
                                       const aiVector3D* mesh,
                                       const unsigned int vertex)
    {
      if (!target || !mesh)
      {
        return glm::dvec3(0.0);
      }

      return glm::dvec3(target[vertex].x, target[vertex].y, target[vertex].z) -
             glm::dvec3(mesh[vertex].x, mesh[vertex].y, mesh[vertex].z);
    }

    // What the transform of normals takes a difference of them by, as it leaves the normal itself unit
    [[nodiscard]] double normalScale(const NormalTransform& normals,
                                     const aiMesh* mesh,
                                     const unsigned int vertex)
    {
      if (!mesh->mNormals)
      {
        return 0.0;
      }

      const aiVector3D& normal = mesh->mNormals[vertex];
      const double length = glm::length(normals.matrix * glm::dvec3(normal.x, normal.y, normal.z));

      return length > 0.0 ? 1.0 / length : 0.0;
    }

    void requireFiniteKeys(const aiMeshMorphAnim& channel,
                           const std::string& path)
    {
      for (unsigned int i = 0; i < channel.mNumKeys; ++i)
      {
        const aiMeshMorphKey& key = channel.mKeys[i];

        if (!std::isfinite(key.mTime) ||
            !std::all_of(key.mWeights, key.mWeights + key.mNumValuesAndWeights,
                         [](const double weight) { return std::isfinite(weight); }))
        {
          throw std::runtime_error("Model has an animation key that is not finite: " + path);
        }
      }
    }

    // The weight of a target at a tick. Assimp does not tell how the file interpolates, so all keys are linear.
    [[nodiscard]] float sampleWeight(const aiMeshMorphAnim& channel,
                                     const size_t weight,
                                     const double tick)
    {
      const aiMeshMorphKey* begin = channel.mKeys;
      const aiMeshMorphKey* end = begin + channel.mNumKeys;
      const aiMeshMorphKey* after = std::upper_bound(begin, end, tick,
        [](const double time, const aiMeshMorphKey& key) { return time < key.mTime; });

      if (after == begin || after == end)
      {
        const aiMeshMorphKey& key = after == end ? *(end - 1) : *after;

        return static_cast<float>(key.mWeights[weight]);
      }

      const aiMeshMorphKey& before = *(after - 1);

      return static_cast<float>(glm::mix(before.mWeights[weight], after->mWeights[weight],
                                         (tick - before.mTime) / (after->mTime - before.mTime)));
    }

    // Which of a key's weights is the first target's. A cubic spline's key has in-tangents, weights and out-tangents,
    // one each for every target, of which Assimp 6 keeps all but the first and the last, as if there were one target.
    [[nodiscard]] size_t firstWeight(const size_t weights,
                                     const size_t targets)
    {
      return weights == 3 * targets - 2 ? targets - 1 : 0;
    }

    [[nodiscard]] bool hasWeights(const aiMeshMorphAnim& channel,
                                  const size_t targets)
    {
      return channel.mNumKeys > 0 && targets > 0 &&
             std::all_of(channel.mKeys, channel.mKeys + channel.mNumKeys, [targets](const aiMeshMorphKey& key) {
               return key.mNumValuesAndWeights == targets || key.mNumValuesAndWeights == 3 * targets - 2;
             });
    }

    [[nodiscard]] std::vector<float> sampleTrack(const aiAnimation& animation,
                                                 const aiMeshMorphAnim& channel,
                                                 const RigClip& clip,
                                                 const size_t weight)
    {
      // A whole number, which the clip's rate was chosen for
      const auto intervals = static_cast<size_t>(std::lround(static_cast<double>(clip.duration) * clip.sampleRate));
      std::vector<float> track(intervals + 1);

      for (size_t i = 0; i < track.size(); ++i)
      {
        const double along = intervals > 0 ? static_cast<double>(i) / static_cast<double>(intervals) : 0.0;
        track[i] = sampleWeight(channel, weight, animation.mDuration * along);
      }

      return track;
    }

    void readClipShapes(const aiAnimation& animation,
                        const std::unordered_map<std::string, uint32_t>& bonesByName,
                        const std::span<const SkinShape> shapes,
                        RigClip& clip,
                        std::vector<std::string>& warnings)
    {
      for (unsigned int i = 0; i < animation.mNumMorphMeshChannels; ++i)
      {
        const aiMeshMorphAnim& channel = *animation.mMorphMeshChannels[i];
        const std::string node = channel.mName.C_Str();
        const auto bone = bonesByName.find(node);
        const auto isOfNode = [&](const SkinShape& shape) {
          return bone != bonesByName.end() && shape.bone == bone->second;
        };
        const auto first = static_cast<size_t>(std::ranges::find_if(shapes, isOfNode) - shapes.begin());
        const auto targets = static_cast<size_t>(std::ranges::count_if(shapes, isOfNode));

        if (!hasWeights(channel, targets))
        {
          warnings.push_back("clip \"" + clip.name + "\": \"" + node +
                             "\" has no skin with the shape keys of its weights, which are skipped");
          continue;
        }

        const size_t offset = firstWeight(channel.mKeys[0].mNumValuesAndWeights, targets);

        for (size_t target = 0; target < targets; ++target)
        {
          clip.shapeTracks[first + target] = sampleTrack(animation, channel, clip, offset + target);
        }
      }
    }

  } // namespace

  RigShapeReader::RigShapeReader(const std::string& path)
    : m_path(path)
  {}

  uint32_t RigShapeReader::takeShapes(const aiMesh* mesh,
                                      const uint32_t bone)
  {
    // A node's meshes come one after another
    auto first = static_cast<uint32_t>(m_shapes.shapes.size());

    while (first > 0 && m_shapes.shapes[first - 1].bone == bone)
    {
      --first;
    }

    for (auto i = static_cast<unsigned int>(m_shapes.shapes.size() - first); i < mesh->mNumAnimMeshes; ++i)
    {
      const aiAnimMesh& target = *mesh->mAnimMeshes[i];
      m_shapes.shapes.push_back({
        .name = target.mName.length > 0 ? std::string(target.mName.C_Str()) : "shape" + std::to_string(i),
        .bone = bone,
        .restWeight = std::isfinite(target.mWeight) ? target.mWeight : 0.0f
      });
    }

    return first;
  }

  void RigShapeReader::appendDelta(const ShapeDelta& delta)
  {
    const glm::vec3 size = glm::abs(delta.position) + glm::abs(delta.normal);
    const float total = size.x + size.y + size.z;

    if (!std::isfinite(total))
    {
      throw std::runtime_error("Model has a shape key that is not finite: " + m_path);
    }

    if (total > 0.0f)
    {
      m_shapes.deltas.push_back(delta);
    }
  }

  void RigShapeReader::append(const aiMesh* mesh,
                              const uint32_t bone,
                              const glm::dmat4& placement)
  {
    const uint32_t firstShape = takeShapes(mesh, bone);
    const glm::dmat3 linear(placement);
    const NormalTransform normals = normalTransform(linear);

    for (unsigned int vertex = 0; vertex < mesh->mNumVertices; ++vertex)
    {
      m_shapes.firstDeltas.push_back(static_cast<uint32_t>(m_shapes.deltas.size()));

      const double scale = normalScale(normals, mesh, vertex);

      for (unsigned int i = 0; i < mesh->mNumAnimMeshes; ++i)
      {
        const aiAnimMesh& target = *mesh->mAnimMeshes[i];

        if (target.mNumVertices != mesh->mNumVertices)
        {
          continue;
        }

        appendDelta({
          .position = glm::vec3(linear * readDelta(target.mVertices, mesh->mVertices, vertex)),
          .shape = firstShape + i,
          .normal = glm::vec3(normals.matrix * readDelta(target.mNormals, mesh->mNormals, vertex) * scale)
        });
      }
    }
  }

  SkinShapes RigShapeReader::finish()
  {
    SkinShapes shapes = std::exchange(m_shapes, {});

    if (shapes.deltas.empty())
    {
      shapes.firstDeltas.clear();
    }
    else
    {
      shapes.firstDeltas.push_back(static_cast<uint32_t>(shapes.deltas.size()));
    }

    return shapes;
  }

  void readShapeTracks(const aiScene* scene,
                       const std::string& path,
                       const std::unordered_map<std::string, uint32_t>& bonesByName,
                       const std::span<const SkinShape> shapes,
                       std::vector<RigClip>& clips,
                       std::vector<std::string>& warnings)
  {
    for (size_t i = 0; i < clips.size(); ++i)
    {
      const aiAnimation& animation = *scene->mAnimations[i];

      for (unsigned int j = 0; j < animation.mNumMorphMeshChannels; ++j)
      {
        requireFiniteKeys(*animation.mMorphMeshChannels[j], path);
      }

      clips[i].shapeTracks.resize(shapes.size());
      readClipShapes(animation, bonesByName, shapes, clips[i], warnings);
    }
  }

} // namespace vke
