#ifndef VKE_RENDEROBJECT_H
#define VKE_RENDEROBJECT_H

#include "components/logicalDevice/DeviceObject.h"
#include "utilities/ChangeMarks.h"
#include "utilities/LodSelection.h"
#include "utilities/TextureScroll.h"
#include "utilities/TraceFeatures.h"
#include "utilities/TransformHistory.h"
#include <glm/gtc/quaternion.hpp>
#include <glm/mat4x4.hpp>
#include <glm/vec2.hpp>
#include <glm/vec4.hpp>
#include <cstdint>
#include <memory>

namespace vke {

  class LogicalDevice;
  class Material;
  class Model;
  class RiggedObject;
  class Texture;

  // The renderer takes a share of one it draws under the cursor, so a std::shared_ptr is to own it
  class RenderObject final : public DeviceObject, public std::enable_shared_from_this<RenderObject> {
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

    // Moves and scales the object's texture and specular map over its model, without touching the model:
    //   sampled uv = model uv * scale + offset + scrolled
    // Applied by every pass that samples them: the object and texturedPlane pipelines, magnifyWhirlMosaic (whose lens
    // stays put while the texture moves under it), picking, outlines and shadows of cut out textures, and ray tracing.
    // Patterns computed from the texture coordinates rather than sampled (ellipticalDots, noisyEllipticalDots) do not
    // follow it, and curtain, bumpyCurtain, cubeMap, crosses and snake sample no object texture in raster views; ray
    // traced views shade all of these with the transformed texture. Scale 1, offset 0 and scroll 0, the defaults, leave
    // the object as its model has it. The values are read when the frame is rendered, at no pipeline or descriptor cost.
    // The setters throw std::invalid_argument for a value that is not finite.
    void setTextureOffset(glm::vec2 offset);
    void setTextureScale(glm::vec2 scale);
    void setTextureScale(float scale);

    // The speed the engine scrolls the texture at, in texture repeats per second along u and v, after the scale: (1, 0)
    // passes one whole image per second at any scale. The sampled coordinate grows, so the image moves toward -u. The
    // distance is accumulated once per frame the object is submitted in, however many views draw it, so a new speed does
    // not move the texture; frames without a submission count in full at the next one, and a zero speed holds the
    // texture where it is. The accumulated distance is wrapped by two repeats, which repeating textures cannot show; a
    // clamped texture (loadTexture with repeat false) slides off and returns every two repeats.
    void setTextureScroll(glm::vec2 speed);

    [[nodiscard]] glm::vec2 getTextureOffset() const;
    [[nodiscard]] glm::vec2 getTextureScale() const;
    [[nodiscard]] glm::vec2 getTextureScroll() const;

    // The distance scrolled as of the last frame the object was submitted and rendered in, within (-2, 2)
    [[nodiscard]] glm::vec2 getTextureScrollOffset() const;

    // What the shaders are given: the scale in xy, offset plus scrolled distance in zw (TextureTransform.glsl)
    [[nodiscard]] glm::vec4 getTextureTransform() const;

    // Scrolls the texture up to time, in seconds on the renderer's frame clock. The renderer calls it (through the const
    // object it is handed) at each submission; the application never does.
    void advanceTextureScroll(double time) const;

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

    // Cuts out the texels of the object's texture whose alpha is below alphaCutoff, for leaves, fences and decal
    // sheets. 0, the default, is off, as no alpha is below it; a value above 1 cuts everything. Throws
    // std::invalid_argument for a value that is not finite or is below 0. Only submissions with the `object` pipeline
    // follow it, in every pass alike: color, velocity, shadows, picking, outlines and ray tracing (in shadows and
    // ray tracing the object's first scene submission decides). texturedPlane keeps its own cutoff of 0.5, and the other pipelines draw their
    // surface whole. A cut-out object costs a texture read in the shadow passes and in every ray that meets it, and
    // stays out of the merged static shadow BLAS.
    void setAlphaCutoff(float alphaCutoff);

    [[nodiscard]] float getAlphaCutoff() const;

    // The model matrix the renderer last submitted this object with, and the one before, for the velocity buffer. The
    // renderer keeps it (Renderer3D::updateSceneData); the application never sets it, and moving the object through the
    // setters is all it takes for the velocity to follow.
    [[nodiscard]] TransformHistory& getTransformHistory() const;

    // The level of detail the renderer draws the object at, kept between frames (Renderer3D::updateSceneData); the
    // application never sets it.
    [[nodiscard]] LodState& getLodState() const;

    // The bits the ray traced path choice asks for (TraceFeatures.h); the application has no use for them.
    [[nodiscard]] uint32_t getTraceFeatures() const;

    // Raised by each setter that changes what is drawn, for the renderer (Revision.h); setting an equal value is no
    // change.
    [[nodiscard]] uint64_t getRevision() const;

    // The revision, for the renderer to be told by it of changes (ChangeMarks.h); the application has no use for it.
    [[nodiscard]] const MarkedRevision& getMarkedRevision() const;

    // Whether it is a part of a RiggedObject, which it then stays for life. The renderer's ray tracer asks; no
    // application has one.
    [[nodiscard]] bool isRigPart() const;

    // The rig it is a part of, for the renderer to report in its place; null for any other object
    [[nodiscard]] std::shared_ptr<RiggedObject> getRiggedObject() const;

  protected:
    // Owns no Vulkan object itself: the material and the model are shut down on their own.
    void destroyVulkanObjects() override {}

  private:
    // Makes its parts and places them
    friend class RiggedObject;

    void updateModelMatrix();

    // A rig's part is placed by a whole matrix, which the position, scale and orientation then do not tell
    void setModelMatrix(const glm::mat4& modelMatrix);

    std::weak_ptr<RiggedObject> m_riggedObject;
    bool m_isRigPart = false;

    std::shared_ptr<Material> m_material;
    std::shared_ptr<Model> m_model;

    glm::vec2 m_textureOffset { 0.0f };
    glm::vec2 m_textureScale { 1.0f };
    glm::vec2 m_textureScrollSpeed { 0.0f };

    glm::vec3 m_position = glm::vec3(0);
    glm::vec3 m_scale = glm::vec3(1);
    glm::quat m_orientation = glm::quat(1, 0, 0, 0);

    // Of the three above, composed when one is set: the renderer reads it several times a frame for every object
    glm::mat4 m_modelMatrix { 1.0f };

    float m_reflectivity = 0.0f;
    float m_refractivity = 0.0f;
    float m_indexOfRefraction = 1.0f;
    bool m_twoSided = false;
    float m_alphaCutoff = 0.0f;
    // Follows the four above and the model matrix
    TraceFeatures m_traceFeatures;

    MarkedRevision m_revision;

    // Written by the renderer while it records, through the const object it is handed
    mutable TransformHistory m_transformHistory;
    mutable TextureScroll m_textureScroll;
    mutable LodState m_lodState;
  };

} // namespace vke

#endif //VKE_RENDEROBJECT_H
