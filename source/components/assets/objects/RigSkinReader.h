#ifndef VKE_RIGSKINREADER_H
#define VKE_RIGSKINREADER_H

#include "PackedModelCache.h"
#include "RiggedModelFile.h"
#include <glm/mat4x4.hpp>
#include <cstdint>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

// A scene's skinned meshes as one skin of a rig. Free of the engine and the GPU, as RiggedModelFile.h is.

struct aiMesh;
struct aiScene;

namespace vke {

  using BonesByName = std::unordered_map<std::string, uint32_t>;

  // The rig's bone for a joint of the mesh. Throws std::runtime_error where the scene has no node of its name; path only
  // appears in the message.
  [[nodiscard]] uint32_t boneOfJoint(const aiMesh* mesh,
                                     unsigned int joint,
                                     const BonesByName& bonesByName,
                                     const std::string& path);

  // Merges skinned meshes, one after another. The scene, the path and the names stay alive as long as it does.
  class RigSkinReader {
  public:
    // restPose is in model space
    RigSkinReader(const aiScene* scene,
                  const std::string& path,
                  const BonesByName& bonesByName,
                  std::vector<BoneTransform> restPose);

    // Takes the mesh, which has joints, and appends what is not kept to warnings. Throws std::runtime_error for a joint
    // with vertices that is no node of the scene or has an inverse bind matrix that is not finite, and for more joints
    // than a SkinVertex can name.
    void append(const aiMesh* mesh,
                std::vector<std::string>& warnings);

    // None where no mesh had a triangle. The reader is empty after.
    [[nodiscard]] std::optional<RigSkin> finish();

  private:
    const aiScene* m_scene;
    const std::string& m_path;
    const BonesByName& m_bonesByName;
    std::vector<BoneTransform> m_restPose;

    ModelGeometry m_geometry;
    RigSkin m_skin;

    // The skin's joint for the bone with this inverse bind matrix, a new one if it has none yet
    [[nodiscard]] uint32_t takeJoint(uint32_t bone,
                                     const glm::mat4& inverseBind);

    // vertices names the mesh's joints, joints gives the skin's for each, and placement takes the mesh into the skin's space
    void appendVertices(const aiMesh* mesh,
                        const std::vector<SkinVertex>& vertices,
                        const std::vector<uint32_t>& joints,
                        const glm::dmat4& placement);

    void appendTriangles(const aiMesh* mesh,
                         uint32_t firstVertex,
                         bool mirrored);
  };

} // namespace vke

#endif //VKE_RIGSKINREADER_H
