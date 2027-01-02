#include "RigPose.h"
#include "RigShapes.h"
#include "RigMatrix.h"
#include <glm/geometric.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>
#include <glm/vec3.hpp>
#include <cmath>
#include <cstdint>
#include <memory>
#include <span>
#include <stdexcept>
#include <string>
#include <utility>

namespace {

  [[noreturn]] void refuse(const char* call,
                           const char* reason)
  {
    throw std::invalid_argument(std::string(call) + ": " + reason);
  }

  void requireParents(const std::span<const vke::RigBone> bones,
                      const char* call)
  {
    for (size_t i = 0; i < bones.size(); ++i)
    {
      const int32_t parent = bones[i].parent;

      if (parent < -1 || (parent >= 0 && static_cast<size_t>(parent) >= i))
      {
        refuse(call, "a bone's parent is not below it");
      }
    }
  }

  [[nodiscard]] bool isFinite(const vke::BoneTransform& transform)
  {
    bool finite = std::isfinite(transform.scale);

    for (int i = 0; i < 3; ++i)
    {
      finite = finite && std::isfinite(transform.translation[i]);
    }

    for (int i = 0; i < 4; ++i)
    {
      finite = finite && std::isfinite(transform.rotation[i]);
    }

    return finite;
  }

  void requireBones(const std::span<const vke::RigBone> bones,
                    const char* call)
  {
    if (bones.empty() || bones.size() > vke::maxRigBones)
    {
      refuse(call, "the number of bones is not 1 to maxRigBones");
    }

    requireParents(bones, call);

    for (const vke::RigBone& bone : bones)
    {
      if (!isFinite(bone.rest))
      {
        refuse(call, "a bone's rest is not finite");
      }
    }
  }

  void requireParts(const vke::RiggedModelFile& file,
                    const char* call)
  {
    if (file.parts.empty() && !file.skin)
    {
      refuse(call, "no parts");
    }

    std::vector<bool> taken(file.bones.size());

    for (const vke::RigPart& part : file.parts)
    {
      if (part.bone >= file.bones.size())
      {
        refuse(call, "a part's bone is out of range");
      }

      if (taken[part.bone])
      {
        refuse(call, "two parts of one bone");
      }

      taken[part.bone] = true;

      if (!part.geometry)
      {
        refuse(call, "a part has no geometry");
      }

      vke::requireTriangles(part.geometry->vertices, part.geometry->indices, call);
    }
  }

  void requireJoints(const std::span<const vke::SkinJoint> joints,
                     const size_t boneCount,
                     const char* call)
  {
    for (const vke::SkinJoint& joint : joints)
    {
      if (joint.bone >= boneCount)
      {
        refuse(call, "a joint's bone is out of range");
      }

      if (!vke::isFiniteMatrix(joint.inverseBind))
      {
        refuse(call, "a joint's inverse bind matrix is not finite");
      }
    }
  }

  void requireSkinVertices(const vke::RigSkin& skin,
                           const char* call)
  {
    for (const vke::SkinVertex& vertex : skin.vertices)
    {
      for (size_t i = 0; i < vke::s_skinInfluences; ++i)
      {
        // The shader reads the matrix of each, whatever its weight
        if (vertex.joints[i] >= skin.joints.size())
        {
          refuse(call, "a vertex names a joint the skin does not have");
        }

        // It would be culled wherever it is
        if (vertex.weights[i] > 0 && skin.joints[vertex.joints[i]].bounds.isEmpty())
        {
          refuse(call, "a joint has no bounds around the vertices it moves");
        }
      }
    }
  }

  void requireSkin(const vke::RigSkin& skin,
                   const size_t boneCount,
                   const char* call)
  {
    if (!skin.geometry || skin.vertices.size() != skin.geometry->vertices.size())
    {
      refuse(call, "the skin does not have joints for every vertex");
    }

    if (skin.vertices.size() > vke::maxSkinVertices)
    {
      refuse(call, "the skin has too many vertices");
    }

    if (!std::isfinite(skin.smoothingReach) || skin.smoothingReach < 0.0f)
    {
      refuse(call, "the skin's smoothing reach is negative or not finite");
    }

    vke::requireTriangles(skin.geometry->vertices, skin.geometry->indices, call);

    requireJoints(skin.joints, boneCount, call);
    requireSkinVertices(skin, call);
    vke::requireShapes(skin, call);
  }

  // Through the origin, with the triangles turned around so that they still face along their normals
  [[nodiscard]] std::shared_ptr<const vke::ModelGeometry> reflect(const vke::ModelGeometry& geometry)
  {
    vke::ModelGeometry reflected = geometry;

    for (vke::Vertex& vertex : reflected.vertices)
    {
      vertex.pos = -vertex.pos;
      vertex.normal = -vertex.normal;
    }

    for (size_t i = 0; i + 2 < reflected.indices.size(); i += 3)
    {
      std::swap(reflected.indices[i + 1], reflected.indices[i + 2]);
    }

    return std::make_shared<const vke::ModelGeometry>(std::move(reflected));
  }

  void requireSize(const size_t size,
                   const size_t boneCount,
                   const char* call)
  {
    if (size != boneCount)
    {
      refuse(call, "the sizes differ");
    }
  }

  // Refuses NaN too
  void requireFraction(const float weight,
                       const char* call)
  {
    if (!(weight >= 0.0f && weight <= 1.0f))
    {
      refuse(call, "a weight is not in [0, 1]");
    }
  }

  // The total of the weights
  [[nodiscard]] float requireWeightedPoses(const std::span<const vke::WeightedPose> poses,
                                           const size_t boneCount,
                                           const char* call)
  {
    if (poses.empty())
    {
      refuse(call, "no poses");
    }

    float total = 0.0f;

    for (const vke::WeightedPose& weighted : poses)
    {
      requireSize(weighted.pose.size(), boneCount, call);

      if (!(weighted.weight >= 0.0f))
      {
        refuse(call, "a weight is negative or not a number");
      }

      total += weighted.weight;
    }

    // An infinite weight, or finite ones that add up to infinity, make the total infinite
    if (!(total > 0.0f && std::isfinite(total)))
    {
      refuse(call, "the total weight is not positive and finite");
    }

    return total;
  }

  // One bone's weighted sum over poses, whose weights add up to 1
  struct BlendSum {
    glm::quat rotation { 0.0f, 0.0f, 0.0f, 0.0f };
    glm::vec3 translation { 0.0f };
    float scale = 0.0f;

    void add(const vke::BoneTransform& bone,
             const float weight)
    {
      if (weight == 0.0f)
      {
        return;
      }

      glm::quat turned = glm::normalize(bone.rotation);

      // A quaternion and its negation turn alike. Aligned with the running sum, not the first pose, so that the sum
      // never cancels to zero and a first pose of nearly no weight does not decide the others' signs.
      if (glm::dot(rotation, turned) < 0.0f)
      {
        turned = -turned;
      }

      rotation = rotation + turned * weight;
      translation += bone.translation * weight;
      scale += bone.scale * weight;
    }

    [[nodiscard]] vke::BoneTransform finish() const
    {
      return { .rotation = glm::normalize(rotation), .translation = translation, .scale = scale };
    }
  };

  [[nodiscard]] vke::BoneTransform mix(const vke::BoneTransform& from,
                                       const vke::BoneTransform& to,
                                       const float weight)
  {
    BlendSum sum;
    sum.add(from, 1.0f - weight);
    sum.add(to, weight);

    return sum.finish();
  }

} // namespace

namespace vke {

  void resolveModelPose(const std::span<const RigBone> bones,
                        const std::span<const BoneTransform> local,
                        const std::span<BoneTransform> model)
  {
    if (local.size() != bones.size() || model.size() != bones.size())
    {
      refuse("resolveModelPose", "not one transform for every bone");
    }

    // Before anything is written, as that may be over local
    requireParents(bones, "resolveModelPose");

    for (size_t i = 0; i < bones.size(); ++i)
    {
      BoneTransform bone = local[i];
      bone.rotation = glm::normalize(bone.rotation);

      if (bones[i].parent >= 0)
      {
        const BoneTransform& parent = model[static_cast<size_t>(bones[i].parent)];
        bone.translation = parent.translation + parent.rotation * (parent.scale * bone.translation);
        bone.rotation = parent.rotation * bone.rotation;
        bone.scale *= parent.scale;
      }

      model[i] = bone;
    }
  }

  std::vector<BoneTransform> resolveRestPose(const std::span<const RigBone> bones)
  {
    std::vector<BoneTransform> pose;
    pose.reserve(bones.size());

    for (const RigBone& bone : bones)
    {
      pose.push_back(bone.rest);
    }

    resolveModelPose(bones, pose, pose);

    return pose;
  }

  BoneTransform turnFromRest(const BoneTransform& rest,
                             const glm::quat turn)
  {
    BoneTransform local = rest;
    local.rotation = glm::normalize(rest.rotation) * glm::normalize(turn);

    return local;
  }

  float angleFromRest(const BoneTransform& rest,
                      const BoneTransform& local)
  {
    const glm::quat turn = glm::conjugate(glm::normalize(rest.rotation)) * glm::normalize(local.rotation);

    // Not acos(w), which loses small angles to rounding. A quaternion and its negation turn alike, hence abs.
    return 2.0f * std::atan2(glm::length(glm::vec3(turn.x, turn.y, turn.z)), std::abs(turn.w));
  }

  void blendPoses(const std::span<const WeightedPose> poses,
                  const std::span<BoneTransform> blended)
  {
    const float total = requireWeightedPoses(poses, blended.size(), "blendPoses");

    for (size_t bone = 0; bone < blended.size(); ++bone)
    {
      BlendSum sum;

      for (const WeightedPose& weighted : poses)
      {
        sum.add(weighted.pose[bone], weighted.weight / total);
      }

      blended[bone] = sum.finish();
    }
  }

  void blendPoses(const std::span<const BoneTransform> from,
                  const std::span<const BoneTransform> to,
                  const float weight,
                  const std::span<BoneTransform> blended)
  {
    requireSize(from.size(), blended.size(), "blendPoses");
    requireSize(to.size(), blended.size(), "blendPoses");
    requireFraction(weight, "blendPoses");

    for (size_t bone = 0; bone < blended.size(); ++bone)
    {
      blended[bone] = mix(from[bone], to[bone], weight);
    }
  }

  void layerPose(const std::span<const BoneTransform> base,
                 const std::span<const BoneTransform> layer,
                 const std::span<const float> boneWeights,
                 const float weight,
                 const std::span<BoneTransform> blended)
  {
    requireSize(base.size(), blended.size(), "layerPose");
    requireSize(layer.size(), blended.size(), "layerPose");
    requireSize(boneWeights.size(), blended.size(), "layerPose");
    requireFraction(weight, "layerPose");

    for (const float boneWeight : boneWeights)
    {
      requireFraction(boneWeight, "layerPose");
    }

    for (size_t bone = 0; bone < blended.size(); ++bone)
    {
      blended[bone] = mix(base[bone], layer[bone], weight * boneWeights[bone]);
    }
  }

  std::vector<float> subtreeWeights(const std::span<const RigBone> bones,
                                    const size_t root)
  {
    requireParents(bones, "subtreeWeights");

    if (root >= bones.size())
    {
      refuse("subtreeWeights", "the root is out of range");
    }

    std::vector<float> weights(bones.size(), 0.0f);
    weights[root] = 1.0f;

    // Parents come before their children
    for (size_t i = root + 1; i < bones.size(); ++i)
    {
      if (bones[i].parent >= 0)
      {
        weights[i] = weights[static_cast<size_t>(bones[i].parent)];
      }
    }

    return weights;
  }

  glm::mat4 toMatrix(const BoneTransform& transform)
  {
    return glm::translate(glm::mat4(1.0f), transform.translation) *
           glm::mat4_cast(glm::normalize(transform.rotation)) *
           glm::scale(glm::mat4(1.0f), glm::vec3(transform.scale));
  }

  void requirePose(const std::span<const BoneTransform> pose,
                   const size_t boneCount,
                   const char* call)
  {
    if (pose.size() != boneCount)
    {
      refuse(call, "not one transform for every bone");
    }

    for (const BoneTransform& bone : pose)
    {
      if (!isFinite(bone))
      {
        refuse(call, "a transform is not finite");
      }
    }
  }

  void requireRig(const RiggedModelFile& file,
                  const char* call)
  {
    requireBones(file.bones, call);
    requireParts(file, call);

    if (file.skin)
    {
      requireSkin(*file.skin, file.bones.size(), call);
    }
  }

  bool isReflectedPart(const BoneTransform& restBone)
  {
    return restBone.scale < 0.0f;
  }

  ModelFile rigPartFile(const RiggedModelFile& file,
                        const size_t part,
                        const std::span<const BoneTransform> restPose)
  {
    const RigPart& source = file.parts[part];

    ModelFile modelFile;
    modelFile.geometry = source.geometry;
    modelFile.path = file.path;
    modelFile.orientation = file.orientation;
    modelFile.doubleSided = source.doubleSided;
    modelFile.alphaCutoff = source.alphaCutoff;
    modelFile.bounds = source.bounds;
    modelFile.uvDensitySquared = source.uvDensitySquared;
    modelFile.rigBone = source.bone;

    if (isReflectedPart(restPose[source.bone]))
    {
      modelFile.geometry = reflect(*source.geometry);
      modelFile.bounds.min = -source.bounds.max;
      modelFile.bounds.max = -source.bounds.min;
    }

    return modelFile;
  }

  glm::mat4 partMatrix(const BoneTransform& bone,
                       const bool reflected)
  {
    const glm::mat4 matrix = toMatrix(bone);

    return reflected ? matrix * glm::scale(glm::mat4(1.0f), glm::vec3(-1.0f)) : matrix;
  }

} // namespace vke
