#ifndef VKE_RIGSHAPEREADER_H
#define VKE_RIGSHAPEREADER_H

#include "RiggedModelFile.h"
#include <glm/mat4x4.hpp>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

// A scene's morph targets as the shapes of a rig's skin, and their animation. Free of the engine and the GPU, as
// RiggedModelFile.h is.

struct aiMesh;
struct aiScene;

namespace vke {

  // Collects the shapes of a skin's meshes, in the order the skin has the meshes. The path stays alive as long as it
  // does.
  class RigShapeReader {
  public:
    explicit RigShapeReader(const std::string& path);

    // bone is the node that has the mesh, and placement takes the mesh into the skin's space. The meshes of a node
    // whose targets have the same names, as those of one glTF mesh do, share their shapes. Throws std::runtime_error
    // for a target that is not finite.
    void append(const aiMesh* mesh,
                uint32_t bone,
                const glm::dmat4& placement);

    // All but the reaches. The reader is empty after.
    [[nodiscard]] SkinShapes finish();

  private:
    const std::string& m_path;
    SkinShapes m_shapes;
    // The first of the shapes of the last mesh that had any
    uint32_t m_firstShape = 0;

    // The first of the mesh's shapes, which are added unless the last mesh shares its own
    [[nodiscard]] uint32_t takeShapes(const aiMesh* mesh,
                                      uint32_t bone);

    void appendDelta(const ShapeDelta& delta);
  };

  // Fills the shapeTracks of the scene's clips, which readRigClips read from it. Appends what is not kept to warnings.
  // Throws std::runtime_error for a key that is not finite.
  void readShapeTracks(const aiScene* scene,
                       const std::string& path,
                       std::span<const RigBone> bones,
                       std::span<const SkinShape> shapes,
                       std::vector<RigClip>& clips,
                       std::vector<std::string>& warnings);

} // namespace vke

#endif //VKE_RIGSHAPEREADER_H
