#ifndef VKE_RIGGEDMODELFILE_H
#define VKE_RIGGEDMODELFILE_H

#include "PackedModelCache.h"
#include "RigBones.h"
#include "utilities/Bounds.h"
#include <glm/gtc/quaternion.hpp>
#include <glm/mat4x4.hpp>
#include <glm/vec3.hpp>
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

  // A shape key: a morph target of one of the file's meshes
  struct SkinShape {
    // The target's, which those of other meshes may have too, or one made of its place in the mesh, such as "shape0",
    // where it has none
    std::string name;
    // The node that has the mesh
    uint32_t bone = 0;
    // What the mesh has it at where nothing else says. A glTF node's own weights, which Assimp does not read, are not
    // in it.
    float restWeight = 0.0f;
  };

  // How far a shape of weight 1 moves a vertex, in the space of the skin's geometry. Laid out as a shader reads it.
  struct ShapeDelta {
    glm::vec3 position { 0.0f };
    uint32_t shape = 0;
    // Added to the unit normal
    glm::vec3 normal { 0.0f };
    float padding = 0.0f;
  };

  static_assert(sizeof(ShapeDelta) == 32);

  // How far a shape of weight 1 takes the vertices that a joint moves, in the joint's bone's space
  struct ShapeReach {
    uint32_t joint = 0;
    uint32_t shape = 0;
    // Around every vertex's offset, and none
    AABB offsets;
  };

  // What the shape keys do to a skin before its joints do (RigShapes.h). A weight is any finite number, and the shapes
  // add up.
  struct SkinShapes {
    // By mesh, each mesh's in the file's order
    std::vector<SkinShape> shapes;
    // Vertex i has the deltas from firstDeltas[i] to firstDeltas[i + 1]: only of shapes that move it. Empty where there
    // are no deltas.
    std::vector<uint32_t> firstDeltas;
    std::vector<ShapeDelta> deltas;
    // By joint, then by shape (findShapeReaches)
    std::vector<ShapeReach> reaches;
  };

  // The file's skinned meshes as one, which a pose bends (RigSkin.h)
  struct RigSkin {
    // In model space, about where the rest pose has it, and exactly there if the meshes were bound in that pose. Its
    // triangles face along their normals.
    std::shared_ptr<const ModelGeometry> geometry;
    // One for every vertex of the geometry
    std::vector<SkinVertex> vertices;
    std::vector<SkinJoint> joints;
    SkinShapes shapes;
    bool doubleSided = false;
    float alphaCutoff = 0.0f;
    // Of the geometry as it is
    AABB bounds;
    // UvDensity.h
    float uvDensitySquared = 0.0f;
    // How far to spread the bends of a pose over the surface, in the geometry's units, for whoever loads the file to
    // set: s_smoothingReach (RigSmoothing.h) suits a figure of human size in meters. It softens joints whose weights
    // change abruptly and keeps twisted limbs round, but thins a bend whose weights are smooth already. It makes loading
    // slower and posing hardly. 0 for none.
    float smoothingReach = 0.0f;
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
  // animations are read as clips, resampled at sampleRate; a file of animations without meshes gives bones and clips
  // and no parts. Throws std::invalid_argument for a null path and a sampleRate that is not finite or not above 0.
  // Throws std::runtime_error where readModelFile does (but for a file without meshes that has animations), for more
  // than maxRigBones nodes, a transform, a shape key or an animation key that is not finite, a joint that is no node of
  // the scene, more joints than a SkinVertex can name, and a clip of a negative or not finite duration or of more than
  // maxClipSamples samples. Any thread, several at once.
  [[nodiscard]] RiggedModelFile readRiggedModelFile(const char* path,
                                                    glm::quat orientation,
                                                    float sampleRate = defaultClipSampleRate,
                                                    SkinnedMeshes skinnedMeshes = SkinnedMeshes::cut);

} // namespace vke

#endif //VKE_RIGGEDMODELFILE_H
