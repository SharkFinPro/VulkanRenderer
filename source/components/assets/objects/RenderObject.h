#ifndef VKE_RENDEROBJECT_H
#define VKE_RENDEROBJECT_H

#include "components/logicalDevice/DeviceObject.h"
#include "utilities/TransformHistory.h"
#include <glm/gtc/quaternion.hpp>
#include <cstdint>
#include <memory>

namespace vke {

  class LogicalDevice;
  class Material;
  class Model;
  class Texture;

  class RenderObject final : public DeviceObject {
  public:
    RenderObject(const std::shared_ptr<LogicalDevice>& logicalDevice,
                 std::shared_ptr<Material> material,
                 std::shared_ptr<Model> model);

    ~RenderObject() override;

    void setPosition(glm::vec3 position);
    void setScale(glm::vec3 scale);
    void setScale(float scale);
    void setOrientationEuler(glm::vec3 orientation);
    void setOrientationQuat(glm::quat orientation);

    [[nodiscard]] glm::vec3 getPosition() const;
    [[nodiscard]] glm::vec3 getScale() const;
    [[nodiscard]] glm::vec3 getOrientationEuler() const;
    [[nodiscard]] glm::quat getOrientationQuat() const;

    [[nodiscard]] const std::shared_ptr<Model>& getModel() const;

    [[nodiscard]] const std::shared_ptr<Material>& getMaterial() const;

    [[nodiscard]] glm::mat4 getModelMatrix() const;

    [[nodiscard]] const std::shared_ptr<Texture>& getTexture() const;

    [[nodiscard]] const std::shared_ptr<Texture>& getSpecularMap() const;

    void setReflectivity(float reflectivity);

    [[nodiscard]] float getReflectivity() const;

    void setRefractivity(float refractivity);

    [[nodiscard]] float getRefractivity() const;

    void setIndexOfRefraction(float indexOfRefraction);

    [[nodiscard]] float getIndexOfRefraction() const;

    // The model matrix the renderer last submitted this object with, and the one before, for the velocity buffer. The
    // renderer keeps it (Renderer3D::updateSceneData); the application never sets it, and moving the object through the
    // setters is all it takes for the velocity to follow.
    [[nodiscard]] TransformHistory& getTransformHistory() const;

  protected:
    // Owns no Vulkan object itself: the material and the model are shut down on their own.
    void destroyVulkanObjects() override {}

  private:
    std::shared_ptr<Material> m_material;
    std::shared_ptr<Model> m_model;

    glm::vec3 m_position = glm::vec3(0);
    glm::vec3 m_scale = glm::vec3(1);
    glm::quat m_orientation = glm::quat(1, 0, 0, 0);

    float m_reflectivity = 0.0f;
    float m_refractivity = 0.0f;
    float m_indexOfRefraction = 1.0f;

    // Written by the renderer while it records, through the const object it is handed
    mutable TransformHistory m_transformHistory;
  };

} // namespace vke

#endif //VKE_RENDEROBJECT_H
