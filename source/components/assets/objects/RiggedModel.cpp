#include "RiggedModel.h"
#include "Model.h"
#include "SkinGeometry.h"
#include <algorithm>
#include <utility>

namespace vke {

  RiggedModel::RiggedModel(std::vector<RigBone> bones,
                           std::vector<BoneTransform> restPose,
                           std::vector<Part> parts,
                           std::shared_ptr<const SkinGeometry> skin)
    : m_bones(std::move(bones)),
      m_restPose(std::move(restPose)),
      m_parts(std::move(parts)),
      m_skin(std::move(skin))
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

  const std::shared_ptr<const SkinGeometry>& RiggedModel::getSkin() const
  {
    return m_skin;
  }

  std::span<const SkinShape> RiggedModel::getShapes() const
  {
    return m_skin ? m_skin->getShapes().shapes : std::span<const SkinShape>();
  }

  bool RiggedModel::isDoubleSided() const
  {
    return (m_skin && m_skin->getSkin().doubleSided) ||
           std::ranges::any_of(m_parts, [](const Part& part) { return part.model->isDoubleSided(); });
  }

  float RiggedModel::getAlphaCutoff() const
  {
    float cutoff = m_skin ? m_skin->getSkin().alphaCutoff : 0.0f;

    for (const Part& part : m_parts)
    {
      cutoff = std::max(cutoff, part.model->getAlphaCutoff());
    }

    return cutoff;
  }

} // namespace vke
