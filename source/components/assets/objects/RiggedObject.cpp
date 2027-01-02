#include "RiggedObject.h"
#include "Model.h"
#include "RenderObject.h"
#include "RigPose.h"
#include "RigShapes.h"
#include "RigSkin.h"
#include "RigSmoothing.h"
#include "RiggedModel.h"
#include "SkinGeometry.h"
#include <glm/gtc/matrix_transform.hpp>
#include <algorithm>
#include <atomic>
#include <cstdint>
#include <utility>

namespace vke {

  namespace {

    // Another for each rig, in order
    uint32_t nextPhase()
    {
      static std::atomic<uint32_t> next { 0 };

      return next.fetch_add(1, std::memory_order_relaxed);
    }

  } // namespace

  std::shared_ptr<RiggedObject> RiggedObject::create(std::shared_ptr<RiggedModel> model,
                                                     std::vector<std::shared_ptr<RenderObject>> parts)
  {
    auto object = std::make_shared<RiggedObject>(Key {}, std::move(model), std::move(parts));

    for (const std::shared_ptr<RenderObject>& part : object->m_parts)
    {
      part->m_riggedObject = object;
      part->m_isRigPart = true;
    }

    return object;
  }

  RiggedObject::RiggedObject(Key,
                             std::shared_ptr<RiggedModel> model,
                             std::vector<std::shared_ptr<RenderObject>> parts)
    : m_model(std::move(model)),
      m_parts(std::move(parts)),
      m_pose(m_model->getRestPose().begin(), m_model->getRestPose().end()),
      m_poseTurns(nextPhase()),
      m_skin(m_model->getSkin())
  {
    for (const SkinShape& shape : m_model->getShapes())
    {
      m_shapeWeights.push_back(shape.restWeight);
    }

    m_shownPose = m_pose;
    m_shownWeights = m_shapeWeights;

    updateParts();
    updateSkin();
  }

  void RiggedObject::takePose()
  {
    std::ranges::copy(m_pose, m_shownPose.begin());
    std::ranges::copy(m_shapeWeights, m_shownWeights.begin());

    updateParts();
    updateSkin();
  }

  void RiggedObject::setSkinMotion(const bool moved)
  {
    RenderObject& skinned = *m_parts.back();

    if (skinned.m_model->setSkinMotion(moved))
    {
      skinned.m_revision.advance();
    }
  }

  uint32_t RiggedObject::getSkinLevel() const
  {
    return m_parts.back()->m_model->getFinestResidentLevel();
  }

  void RiggedObject::setSkinLevel(const uint32_t level)
  {
    if (level == getSkinLevel())
    {
      return;
    }

    RenderObject& skinned = *m_parts.back();
    skinned.m_model->setPosedLevel(level);
    skinned.m_revision.advance();
    m_blasRefits.changeTriangles();
  }

  void RiggedObject::updateParts()
  {
    const glm::mat4 object = glm::translate(glm::mat4(1.0f), m_position)
                             * glm::mat4(m_orientation)
                             * glm::scale(glm::mat4(1.0f), m_scale);
    const std::span<const RiggedModel::Part> parts = m_model->getParts();

    for (size_t i = 0; i < parts.size(); ++i)
    {
      m_parts[i]->setModelMatrix(object * partMatrix(m_shownPose[parts[i].bone], parts[i].reflected));
    }

    // The pose is in its vertices
    if (m_skin)
    {
      m_parts.back()->setModelMatrix(object);
    }
  }

  void RiggedObject::updateSkin()
  {
    if (!m_skin)
    {
      return;
    }

    RenderObject& skinned = *m_parts.back();
    AABB bounds = skinnedBounds(m_skin->getJoints(), m_shownPose, m_skin->getShapes().reaches, m_shownWeights);

    if (const SkinSmoothing& smoothing = m_skin->getSmoothing(); m_smoothed && smoothing.isSmoothed)
    {
      const glm::vec3 margin(measureSmoothingMargin(m_skin->getJoints(), m_shownPose, smoothing.largestOffset,
                                                    smoothing.shapeLengths, m_shownWeights));
      bounds.min -= margin;
      bounds.max += margin;
    }

    skinned.m_model->setBounds(bounds);
    skinned.m_revision.advance();
    m_skinHistory.changePose();
    m_blasRefits.changeShape();
  }

  void RiggedObject::setPosition(const glm::vec3 position)
  {
    m_position = position;
    updateParts();
  }

  void RiggedObject::setScale(const glm::vec3 scale)
  {
    m_scale = scale;
    updateParts();
  }

  void RiggedObject::setScale(const float scale)
  {
    setScale(glm::vec3(scale));
  }

  void RiggedObject::setOrientationEuler(const glm::vec3 orientation)
  {
    m_orientation = glm::quat(glm::radians(orientation));
    updateParts();
  }

  void RiggedObject::setOrientationQuat(const glm::quat orientation)
  {
    m_orientation = glm::normalize(orientation);
    updateParts();
  }

  glm::vec3 RiggedObject::getPosition() const
  {
    return m_position;
  }

  glm::vec3 RiggedObject::getScale() const
  {
    return m_scale;
  }

  glm::vec3 RiggedObject::getOrientationEuler() const
  {
    return glm::degrees(glm::eulerAngles(m_orientation));
  }

  glm::quat RiggedObject::getOrientationQuat() const
  {
    return m_orientation;
  }

  void RiggedObject::setPose(const std::span<const BoneTransform> modelSpace)
  {
    requirePose(modelSpace, m_pose.size(), "RiggedObject::setPose");

    // Skinning a pose again would cost as much as another one
    if (std::ranges::equal(m_pose, modelSpace))
    {
      return;
    }

    // One by one, as it may be what getPose gave
    for (size_t i = 0; i < m_pose.size(); ++i)
    {
      m_pose[i] = modelSpace[i];
    }

    m_poseTurns.change();
  }

  std::span<const BoneTransform> RiggedObject::getPose() const
  {
    return m_pose;
  }

  void RiggedObject::setShapeWeights(const std::span<const float> weights)
  {
    requireShapeWeights(weights, m_shapeWeights.size(), "RiggedObject::setShapeWeights");

    if (std::ranges::equal(m_shapeWeights, weights))
    {
      return;
    }

    std::ranges::copy(weights, m_shapeWeights.begin());
    m_poseTurns.change();
  }

  std::span<const float> RiggedObject::getShapeWeights() const
  {
    return m_shapeWeights;
  }

  void RiggedObject::setSmoothed(const bool smoothed)
  {
    if (m_smoothed == smoothed)
    {
      return;
    }

    m_smoothed = smoothed;

    if (m_skin && m_skin->getSmoothing().isSmoothed)
    {
      m_poseTurns.require();
    }
  }

  bool RiggedObject::isSmoothed() const
  {
    return m_smoothed && m_skin && m_skin->getSmoothing().isSmoothed;
  }

  const std::shared_ptr<RiggedModel>& RiggedObject::getRiggedModel() const
  {
    return m_model;
  }

  const std::shared_ptr<Material>& RiggedObject::getMaterial() const
  {
    return m_parts.front()->getMaterial();
  }

  void RiggedObject::setTextureOffset(const glm::vec2 offset)
  {
    for (const auto& part : m_parts)
    {
      part->setTextureOffset(offset);
    }
  }

  void RiggedObject::setTextureScale(const glm::vec2 scale)
  {
    for (const auto& part : m_parts)
    {
      part->setTextureScale(scale);
    }
  }

  void RiggedObject::setTextureScale(const float scale)
  {
    setTextureScale(glm::vec2(scale));
  }

  void RiggedObject::setTextureScroll(const glm::vec2 speed)
  {
    for (const auto& part : m_parts)
    {
      part->setTextureScroll(speed);
    }
  }

  void RiggedObject::setReflectivity(const float reflectivity)
  {
    for (const auto& part : m_parts)
    {
      part->setReflectivity(reflectivity);
    }
  }

  void RiggedObject::setRefractivity(const float refractivity)
  {
    for (const auto& part : m_parts)
    {
      part->setRefractivity(refractivity);
    }
  }

  void RiggedObject::setIndexOfRefraction(const float indexOfRefraction)
  {
    for (const auto& part : m_parts)
    {
      part->setIndexOfRefraction(indexOfRefraction);
    }
  }

  void RiggedObject::setTwoSided(const bool twoSided)
  {
    for (const auto& part : m_parts)
    {
      part->setTwoSided(twoSided);
    }
  }

  void RiggedObject::setAlphaCutoff(const float alphaCutoff)
  {
    for (const auto& part : m_parts)
    {
      part->setAlphaCutoff(alphaCutoff);
    }
  }

  glm::vec2 RiggedObject::getTextureOffset() const
  {
    return m_parts.front()->getTextureOffset();
  }

  glm::vec2 RiggedObject::getTextureScale() const
  {
    return m_parts.front()->getTextureScale();
  }

  glm::vec2 RiggedObject::getTextureScroll() const
  {
    return m_parts.front()->getTextureScroll();
  }

  glm::vec2 RiggedObject::getTextureScrollOffset() const
  {
    return m_parts.front()->getTextureScrollOffset();
  }

  float RiggedObject::getReflectivity() const
  {
    return m_parts.front()->getReflectivity();
  }

  float RiggedObject::getRefractivity() const
  {
    return m_parts.front()->getRefractivity();
  }

  float RiggedObject::getIndexOfRefraction() const
  {
    return m_parts.front()->getIndexOfRefraction();
  }

  bool RiggedObject::isTwoSided() const
  {
    return m_parts.front()->isTwoSided();
  }

  float RiggedObject::getAlphaCutoff() const
  {
    return m_parts.front()->getAlphaCutoff();
  }

} // namespace vke
