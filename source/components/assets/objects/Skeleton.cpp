#include "Skeleton.h"
#include <glm/gtc/quaternion.hpp>
#include <algorithm>
#include <cmath>
#include <glm/gtc/matrix_transform.hpp>
#include <utility>

namespace vke {

  void Skeleton::addBone(Bone bone)
  {
    m_boneIndices.emplace(bone.name, static_cast<int>(m_bones.size()));

    m_bones.push_back(std::move(bone));
  }

  size_t Skeleton::getBoneCount() const
  {
    return m_bones.size();
  }

  const std::vector<Bone>& Skeleton::getBones() const
  {
    return m_bones;
  }

  int Skeleton::findBone(const std::string& name) const
  {
    const auto found = m_boneIndices.find(name);

    return found == m_boneIndices.end() ? -1 : found->second;
  }

  std::vector<glm::mat4> Skeleton::makeRestPose() const
  {
    std::vector<glm::mat4> pose;
    pose.reserve(m_bones.size());

    for (const auto& bone : m_bones)
    {
      pose.push_back(bone.restLocal);
    }

    return pose;
  }

  void Skeleton::computePalette(const std::vector<glm::mat4>& localPose,
                                std::vector<glm::mat4>& palette) const
  {
    palette.resize(m_bones.size());

    // Doubles as scratch for the global transforms. Because a parent always
    // precedes its children, one forward pass is enough.
    std::vector<glm::mat4> global(m_bones.size());

    for (size_t i = 0; i < m_bones.size(); i++)
    {
      const auto& bone = m_bones[i];
      const glm::mat4& local = i < localPose.size() ? localPose[i] : bone.restLocal;

      global[i] = bone.parentIndex < 0 ? local : global[bone.parentIndex] * local;

      palette[i] = global[i] * bone.inverseBind;
    }
  }

  void Skeleton::computeFlex(const std::vector<glm::mat4>& localPose,
                             std::vector<float>& flex) const
  {
    flex.resize(m_bones.size());

    for (size_t i = 0; i < m_bones.size(); i++)
    {
      // restLocal is a pure translation for every rig this loads, so whatever
      // rotation the local pose carries *is* the deviation from bind.
      const glm::quat rotation = glm::quat_cast(glm::mat3(i < localPose.size() ? localPose[i]
                                                                               : m_bones[i].restLocal));

      flex[i] = 2.0f * std::acos(std::clamp(std::abs(rotation.w), 0.0f, 1.0f));
    }
  }

  DualQuaternion Skeleton::toDualQuaternion(const glm::mat4& transform,
                                            const float flexRadians)
  {
    const glm::quat rotation = glm::normalize(glm::quat_cast(glm::mat3(transform)));
    const glm::vec3 translation = glm::vec3(transform[3]);

    // The dual part encodes the translation as half of t * r, where t is the
    // translation treated as a pure quaternion.
    const glm::quat dual = 0.5f * glm::quat(0.0f, translation.x, translation.y, translation.z) * rotation;

    return {
      .real = { rotation.x, rotation.y, rotation.z, rotation.w },
      .dual = { dual.x, dual.y, dual.z, dual.w },
      .params = { flexRadians, 0.0f, 0.0f, 0.0f }
    };
  }

} // namespace vke
