#ifndef VKE_RIGGEDMODELFILE_H
#define VKE_RIGGEDMODELFILE_H

#include "PackedModelCache.h"
#include "utilities/Bounds.h"
#include <glm/gtc/quaternion.hpp>
#include <glm/vec3.hpp>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

// A model file read as a skeleton with rigid parts. No device, so it can be checked headless.

namespace vke {

  // The most bones, which are the file's nodes, that a rigged model may have
  inline constexpr size_t maxRigBones = 256;

  // A bone relative to its parent: scaled, then rotated, then moved
  struct BoneTransform {
    glm::quat rotation { 1.0f, 0.0f, 0.0f, 0.0f };
    glm::vec3 translation { 0.0f };
    // Negative where the bone is mirrored
    float scale = 1.0f;
  };

  struct RigBone {
    // The node's, or one made of its place in the file, such as "nodes[3]", where it has none
    std::string name;
    // The parent's index, which is below the bone's own; -1 for the root
    int32_t parent = -1;
    BoneTransform rest;
  };

  // What moves with one bone
  struct RigPart {
    uint32_t bone = 0;
    // The vertices are in the bone's space
    std::shared_ptr<const ModelGeometry> geometry;
    bool doubleSided = false;
    float alphaCutoff = 0.0f;
    AABB bounds;
    // UvDensity.h
    float uvDensitySquared = 0.0f;
  };

  struct RigClip {
    std::string name;
    float duration = 0.0f;
    float sampleRate = 0.0f;
    std::vector<std::vector<BoneTransform>> tracks;
  };

  struct RiggedModelFile {
    // absoluteModelPath of the file, and how the model was turned, which the root's rest includes
    std::string path;
    glm::quat orientation { 1.0f, 0.0f, 0.0f, 0.0f };
    std::vector<RigBone> bones;
    // At most one per bone, in the order of the bones
    std::vector<RigPart> parts;
    // Always empty: the file's animations are not read
    std::vector<RigClip> clips;
    // What of the file is not kept as it is
    std::vector<std::string> warnings;
  };

  // Whether the file has animations or a skinned mesh. Throws std::invalid_argument for a null path and
  // std::runtime_error for a file that fails to import. Any thread, several at once.
  [[nodiscard]] bool modelFileHasRig(const char* path);

  // Reads the file's nodes as bones and its meshes as parts. A skinned mesh is cut into rigid parts: each triangle goes
  // to the strongest joint of its first vertex, so joints that blend show gaps. Every part's triangles face along their
  // normals in the bone's space, and so the other way where the bone is mirrored.
  // Throws std::invalid_argument for a null path, and std::runtime_error where readModelFile does, for more than
  // maxRigBones nodes, a transform that is not finite and a joint that is no node of the scene. Any thread, several at
  // once.
  [[nodiscard]] RiggedModelFile readRiggedModelFile(const char* path,
                                                    glm::quat orientation);

} // namespace vke

#endif //VKE_RIGGEDMODELFILE_H
