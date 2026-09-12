#ifndef VKE_SKELETON_H
#define VKE_SKELETON_H

#include <glm/mat4x4.hpp>
#include <glm/vec4.hpp>
#include <string>
#include <unordered_map>
#include <vector>

namespace vke {

  // A rigid transform as a pair of quaternions, both stored xyzw. Blending
  // these instead of matrices is what separates dual quaternion skinning from
  // linear blend skinning: averaging matrices shrinks a bent joint towards the
  // chord between its two poses, which is the familiar collapsed elbow.
  struct DualQuaternion {
    glm::vec4 real { 0.0f, 0.0f, 0.0f, 1.0f };
    glm::vec4 dual { 0.0f, 0.0f, 0.0f, 0.0f };
    // x: radians this bone has rotated from bind, driving the muscle bulge and
    // skin crease. yzw spare. Here rather than in a second buffer so the shaders
    // need one binding.
    glm::vec4 params { 0.0f, 0.0f, 0.0f, 0.0f };
  };

  struct Bone {
    std::string name;
    // Index into the bone list, or -1 for a root. Always less than this bone's
    // own index -- see Skeleton's ordering guarantee.
    int parentIndex = -1;
    // Maps a vertex from model space into this bone's local space. Assimp calls
    // this the offset matrix.
    glm::mat4 inverseBind { 1.0f };
    // The bone's transform relative to its parent in the bind pose. Posing
    // replaces this rather than adding to it.
    glm::mat4 restLocal { 1.0f };
  };

  // Bones are stored so that a parent always precedes its children, which lets
  // the palette be evaluated in one forward pass with no recursion.
  class Skeleton {
  public:
    void addBone(Bone bone);

    [[nodiscard]] size_t getBoneCount() const;

    [[nodiscard]] const std::vector<Bone>& getBones() const;

    // Returns -1 when no bone carries the name.
    [[nodiscard]] int findBone(const std::string& name) const;

    [[nodiscard]] std::vector<glm::mat4> makeRestPose() const;

    // `palette` is resized to the bone count.
    void computePalette(const std::vector<glm::mat4>& localPose,
                        std::vector<glm::mat4>& palette) const;

    // Assumes a rigid transform -- rotation and translation only. That holds for
    // any pose built from joint rotations, but a bind pose with baked scale
    // would lose it.
    [[nodiscard]] static DualQuaternion toDualQuaternion(const glm::mat4& transform,
                                                        float flexRadians = 0.0f);

    // Radians from bind, per bone. `flex` is resized to the bone count.
    void computeFlex(const std::vector<glm::mat4>& localPose,
                     std::vector<float>& flex) const;

  private:
    std::vector<Bone> m_bones;
    std::unordered_map<std::string, int> m_boneIndices;
  };

} // namespace vke

#endif //VKE_SKELETON_H
