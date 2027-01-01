#include "RiggedModel.h"
#include "Model.h"
#include <algorithm>
#include <utility>

namespace vke {

  RiggedModel::RiggedModel(std::vector<RigBone> bones,
                           std::vector<BoneTransform> restPose,
                           std::vector<Part> parts)
    : m_bones(std::move(bones)),
      m_restPose(std::move(restPose)),
      m_parts(std::move(parts))
  {}

  std::span<const RigBone> RiggedModel::getBones() const
  {
    return m_bones;
  }

  std::span<const BoneTransform> RiggedModel::getRestPose() const
  {
    return m_restPose;
  }

  std::span<const RiggedModel::Part> RiggedModel::getParts() const
  {
    return m_parts;
  }

  bool RiggedModel::isDoubleSided() const
  {
    return std::ranges::any_of(m_parts, [](const Part& part) { return part.model->isDoubleSided(); });
  }

  float RiggedModel::getAlphaCutoff() const
  {
    float cutoff = 0.0f;

    for (const Part& part : m_parts)
    {
      cutoff = std::max(cutoff, part.model->getAlphaCutoff());
    }

    return cutoff;
  }

} // namespace vke
