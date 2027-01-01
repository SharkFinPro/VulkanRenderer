#include "RigPose.h"
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>
#include <glm/vec3.hpp>
#include <cmath>
#include <cstdint>
#include <memory>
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
    if (file.parts.empty())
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
