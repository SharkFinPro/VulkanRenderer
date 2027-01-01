#include "RenderObject.h"
#include "Material.h"
#include "Model.h"
#include "components/logicalDevice/LogicalDevice.h"
#include <glm/gtc/matrix_transform.hpp>
#include <cmath>
#include <stdexcept>

namespace vke {

  RenderObject::RenderObject(const std::shared_ptr<LogicalDevice>& logicalDevice,
                             std::shared_ptr<Material> material,
                             std::shared_ptr<Model> model)
    : DeviceObject(logicalDevice, ResourceKind::renderObject),
      m_material(std::move(material)),
      m_model(std::move(model))
  {
    updateModelMatrix();
  }

  RenderObject::~RenderObject()
  {
    if (!m_logicalDevice)
    {
      return;
    }

    // Frames in flight may still draw this object's model and sample its material.
    m_logicalDevice->retire(std::move(m_material));
    m_logicalDevice->retire(std::move(m_model));
  }

  void RenderObject::setPosition(const glm::vec3 position)
  {
    if (m_revision.assign(m_position, position))
    {
      updateModelMatrix();
    }
  }

  void RenderObject::setScale(const glm::vec3 scale)
  {
    if (m_revision.assign(m_scale, scale))
    {
      updateModelMatrix();
    }
  }

  void RenderObject::setScale(const float scale)
  {
    setScale(glm::vec3(scale));
  }

  void RenderObject::setOrientationEuler(const glm::vec3 orientation)
  {
    if (m_revision.assign(m_orientation, glm::quat(glm::radians(orientation))))
    {
      updateModelMatrix();
    }
  }

  void RenderObject::setOrientationQuat(const glm::quat orientation)
  {
    if (m_revision.assign(m_orientation, glm::normalize(orientation)))
    {
      updateModelMatrix();
    }
  }

  glm::vec3 RenderObject::getPosition() const
  {
    return m_position;
  }

  glm::vec3 RenderObject::getScale() const
  {
    return m_scale;
  }

  glm::vec3 RenderObject::getOrientationEuler() const
  {
    return glm::degrees(glm::eulerAngles(m_orientation));
  }

  glm::quat RenderObject::getOrientationQuat() const
  {
    return m_orientation;
  }

  const std::shared_ptr<Model>& RenderObject::getModel() const
  {
    return m_model;
  }

  const std::shared_ptr<Material>& RenderObject::getMaterial() const
  {
    return m_material;
  }

  TransformHistory& RenderObject::getTransformHistory() const
  {
    return m_transformHistory;
  }

  LodState& RenderObject::getLodState() const
  {
    return m_lodState;
  }

  uint64_t RenderObject::getRevision() const
  {
    return m_revision.get();
  }

  const MarkedRevision& RenderObject::getMarkedRevision() const
  {
    return m_revision;
  }

  glm::mat4 RenderObject::getModelMatrix() const
  {
    return m_modelMatrix;
  }

  void RenderObject::updateModelMatrix()
  {
    m_modelMatrix = glm::translate(glm::mat4(1.0f), m_position)
                    * glm::mat4(m_orientation)
                    * glm::scale(glm::mat4(1.0f), m_scale);

    m_traceFeatures.setModelMatrix(m_modelMatrix);
  }

  void RenderObject::setModelMatrix(const glm::mat4& modelMatrix)
  {
    if (m_revision.assign(m_modelMatrix, modelMatrix))
    {
      m_traceFeatures.setModelMatrix(m_modelMatrix);
    }
  }

  bool RenderObject::isRigPart() const
  {
    return m_isRigPart;
  }

  std::shared_ptr<RiggedObject> RenderObject::getRiggedObject() const
  {
    return m_riggedObject.lock();
  }

  const std::shared_ptr<Texture>& RenderObject::getTexture() const
  {
    return m_material->getTexture();
  }

  const std::shared_ptr<Texture>& RenderObject::getSpecularMap() const
  {
    return m_material->getSpecularMap();
  }

  void RenderObject::setTextureOffset(const glm::vec2 offset)
  {
    requireFiniteTextureValue(offset, "RenderObject::setTextureOffset");

    m_revision.assign(m_textureOffset, offset);
  }

  void RenderObject::setTextureScale(const glm::vec2 scale)
  {
    requireFiniteTextureValue(scale, "RenderObject::setTextureScale");

    m_revision.assign(m_textureScale, scale);
  }

  void RenderObject::setTextureScale(const float scale)
  {
    setTextureScale(glm::vec2(scale));
  }

  void RenderObject::setTextureScroll(const glm::vec2 speed)
  {
    requireFiniteTextureValue(speed, "RenderObject::setTextureScroll");

    m_revision.assign(m_textureScrollSpeed, speed);
  }

  glm::vec2 RenderObject::getTextureOffset() const
  {
    return m_textureOffset;
  }

  glm::vec2 RenderObject::getTextureScale() const
  {
    return m_textureScale;
  }

  glm::vec2 RenderObject::getTextureScroll() const
  {
    return m_textureScrollSpeed;
  }

  glm::vec2 RenderObject::getTextureScrollOffset() const
  {
    return glm::vec2(m_textureScroll.offset);
  }

  glm::vec4 RenderObject::getTextureTransform() const
  {
    return packTextureTransform(m_textureScale, m_textureOffset, m_textureScroll.offset);
  }

  void RenderObject::advanceTextureScroll(const double time) const
  {
    m_textureScroll.advance(m_textureScrollSpeed, time);
  }

  void RenderObject::setReflectivity(const float reflectivity)
  {
    if (m_revision.assign(m_reflectivity, reflectivity))
    {
      m_traceFeatures.setReflectivity(reflectivity);
    }
  }

  float RenderObject::getReflectivity() const
  {
    return m_reflectivity;
  }

  void RenderObject::setRefractivity(const float refractivity)
  {
    if (m_revision.assign(m_refractivity, refractivity))
    {
      m_traceFeatures.setRefractivity(refractivity);
    }
  }

  float RenderObject::getRefractivity() const
  {
    return m_refractivity;
  }

  void RenderObject::setIndexOfRefraction(const float indexOfRefraction)
  {
    m_revision.assign(m_indexOfRefraction, indexOfRefraction);
  }

  float RenderObject::getIndexOfRefraction() const
  {
    return m_indexOfRefraction;
  }

  void RenderObject::setTwoSided(const bool twoSided)
  {
    if (m_revision.assign(m_twoSided, twoSided))
    {
      m_traceFeatures.setTwoSided(twoSided);
    }
  }

  bool RenderObject::isTwoSided() const
  {
    return m_twoSided;
  }

  void RenderObject::setAlphaCutoff(const float alphaCutoff)
  {
    if (!std::isfinite(alphaCutoff) || alphaCutoff < 0.0f)
    {
      throw std::invalid_argument("RenderObject::setAlphaCutoff: alphaCutoff must be finite and not below 0");
    }

    if (m_revision.assign(m_alphaCutoff, alphaCutoff))
    {
      m_traceFeatures.setAlphaCutoff(alphaCutoff);
    }
  }

  float RenderObject::getAlphaCutoff() const
  {
    return m_alphaCutoff;
  }

  uint32_t RenderObject::getTraceFeatures() const
  {
    return m_traceFeatures.get();
  }

} // namespace vke