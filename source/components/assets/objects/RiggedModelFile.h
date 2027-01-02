#ifndef VKE_RIGGEDMODELFILE_H
#define VKE_RIGGEDMODELFILE_H

#include "PackedModelCache.h"
#include "RigBones.h"
#include "utilities/Bounds.h"
#include <glm/gtc/quaternion.hpp>
#include <glm/mat4x4.hpp>
#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

// A model file read as a skeleton with rigid parts, and a skin where that is asked for. No device, so it can be
// checked headless.

namespace vke {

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

  // The most vertices of a skin that is drawn, which one dispatch takes
  inline constexpr size_t maxSkinVertices = 65535 * 64;

  // The joints that may move a vertex
  inline constexpr size_t s_skinInfluences = 4;

  // What a vertex's weights add up to
  inline constexpr uint16_t s_skinWeightOne = 65535;

  // Which joints move a vertex, the strongest first. One without weight names a joint
  // that is there.
  struct SkinVertex {
    std::array<uint16_t, s_skinInfluences> joints {};
    std::array<uint16_t, s_skinInfluences> weights {};
  };

  static_assert(sizeof(SkinVertex) == 16);

  // A bone that moves vertices of a skin. A bone has several where meshes were bound to it in different ways.
  struct SkinJoint {
    uint32_t bone = 0;
    // Takes the skin's geometry into the bone's space
    glm::mat4 inverseBind { 1.0f };
    // In the bone's space, of the vertices it moves
    AABB bounds;
  };

  // The file's skinned meshes as one, which a pose bends (RigSkin.h)
  struct RigSkin {
    // In model space, about where the rest pose has it, and exactly there if the meshes were bound in that pose. Its
    // triangles face along their normals.
    std::shared_ptr<const ModelGeometry> geometry;
    // One for every vertex of the geometry
    std::vector<SkinVertex> vertices;
    std::vector<SkinJoint> joints;
    bool doubleSided = false;
    float alphaCutoff = 0.0f;
    // Of the geometry as it is
    AABB bounds;
    // UvDensity.h
    float uvDensitySquared = 0.0f;
  };

  enum class SkinnedMeshes : uint8_t {
    // Into rigid parts: each triangle goes to the strongest joint of its first vertex, so joints that blend show gaps
    cut,
    // Whole, as RiggedModelFile::skin
    keep
  };

  struct RiggedModelFile {
    // absoluteModelPath of the file, and how the model was turned, which the root's rest includes
    std::string path;
    glm::quat orientation { 1.0f, 0.0f, 0.0f, 0.0f };
    std::vector<RigBone> bones;
    // At most one per bone, in the order of the bones
    std::vector<RigPart> parts;
    // None unless SkinnedMeshes::keep was asked for and the file has a skinned mesh
    std::optional<RigSkin> skin;
    // The file's animations, in its order
    std::vector<RigClip> clips;
    // What of the file is not kept as it is, and what of its skins will look wrong once posed (RigDefects.h)
    std::vector<std::string> warnings;
  };

  // Whether the file has animations or a skinned mesh. Throws std::invalid_argument for a null path and
  // std::runtime_error for a file that fails to import. Any thread, several at once.
  [[nodiscard]] bool modelFileHasRig(const char* path);

  // Reads the file's nodes as bones and its meshes as parts, but skinned ones as skinnedMeshes says. Every part's
  // triangles face along their normals in the bone's space, and so the other way where the bone is mirrored. The
  // animations are read as clips, resampled at sampleRate; a file of animations without meshes gives bones and clips and no parts.
  // Throws std::invalid_argument for a null path and a sampleRate that is not finite or not above 0. Throws
  // std::runtime_error where readModelFile does (but for a file without meshes that has animations), for more than
  // maxRigBones nodes, a transform or an animation key that is not finite, a joint that is no node of the scene, more
  // joints than a SkinVertex can name, and a clip of a negative or not finite duration or of more than maxClipSamples
  // samples. Any thread, several at once.
  [[nodiscard]] RiggedModelFile readRiggedModelFile(const char* path,
                                                    glm::quat orientation,
                                                    float sampleRate = defaultClipSampleRate,
                                                    SkinnedMeshes skinnedMeshes = SkinnedMeshes::cut);

} // namespace vke

#endif //VKE_RIGGEDMODELFILE_H
