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

    // A two-sided object is drawn, lit, picked and traced from both sides of its triangles, a back face with its normal
    // turned toward the viewer; for single sheets such as leaves or flags. Off by default. The front of a triangle is its
    // counter-clockwise side, which its vertex normals must point to. Per pipeline: object, ellipticalDots,
    // noisyEllipticalDots, cubeMap and snake stop culling back faces and turn their normals; curtain and bumpyCurtain
    // draw both sides already and turn their normals; magnifyWhirlMosaic and texturedPlane are unlit and draw both sides
    // already; crosses draws lines, which have no sides. Shadows, picking and ray tracing follow the option under every
    // pipeline (an outline shows both sides without it).
    //
    // A two-sided sheet has no inside: its refractivity lets the traced ray through unbent from either side, blended by
    // that share, and its index of refraction is ignored.
    void setTwoSided(bool twoSided);

    [[nodiscard]] bool isTwoSided() const;

    // Cuts out the texels of the object's texture whose alpha is below alphaCutoff, for leaves, fences and decal sheets.
    // 0, the default, is off, as no alpha is below it; a value above 1 cuts everything. Throws std::invalid_argument for a
    // value that is not finite or is below 0. The color drawn follows it for the `object` pipeline; texturedPlane keeps
    // its own cutoff of 0.5, and the other pipelines draw their surface whole. Shadows and ray tracing follow it under
    // every pipeline that casts and traces, and so do picking and outlines. A cut-out object costs a texture read in the
    // shadow passes and in every ray that meets it, and stays out of the merged static shadow BLAS.
    void setAlphaCutoff(float alphaCutoff);

    [[nodiscard]] float getAlphaCutoff() const;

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
    bool m_twoSided = false;
    float m_alphaCutoff = 0.0f;

    // Written by the renderer while it records, through the const object it is handed
    mutable TransformHistory m_transformHistory;
  };

} // namespace vke

#endif //VKE_RENDEROBJECT_H
