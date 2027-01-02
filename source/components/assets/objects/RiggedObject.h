#ifndef VKE_RIGGEDOBJECT_H
#define VKE_RIGGEDOBJECT_H

#include "RiggedModelFile.h"
#include "utilities/BlasRefits.h"
#include "utilities/Bounds.h"
#include "utilities/LodSelection.h"
#include "utilities/PoseTurns.h"
#include "utilities/SkinHistory.h"
#include <glm/gtc/quaternion.hpp>
#include <glm/vec2.hpp>
#include <glm/vec3.hpp>
#include <cstdint>
#include <memory>
#include <span>
#include <vector>

namespace vke {

  class Material;
  class RenderObject;
  class RiggedModel;
  class SkinGeometry;

  // A RiggedModel placed in the world in a pose (AssetManager::loadRiggedObject), drawn with
  // Renderer3D::renderRiggedObject. Inside, each part is a render object of its own that the application never sees,
  // and so is a skinned mesh, whose vertices every rig has a copy of; they share one material, and every setter here
  // goes to all of them. None of the transform setters, setPose or setShapeWeights allocates.
  //
  // A pose that mirrors a bone its rest does not, or the other way round, and a scale of the object that mirrors, draw
  // one-sided parts inside out, as such a scale does a RenderObject.
  class RiggedObject {
    // Only create makes one, as it links the parts back to it
    class Key {
      friend class RiggedObject;
      Key() = default;
    };

  public:
    // parts are render objects of model's parts, in their order, then one of a posed copy of its skin if it has one.
    // For AssetManager.
    [[nodiscard]] static std::shared_ptr<RiggedObject> create(std::shared_ptr<RiggedModel> model,
                                                              std::vector<std::shared_ptr<RenderObject>> parts);

    RiggedObject(Key key,
                 std::shared_ptr<RiggedModel> model,
                 std::vector<std::shared_ptr<RenderObject>> parts);

    // A copy would share the parts, which name one rig
    RiggedObject(const RiggedObject&) = delete;
    RiggedObject& operator=(const RiggedObject&) = delete;

    void setPosition(glm::vec3 position);
    void setScale(glm::vec3 scale);
    void setScale(float scale);
    void setOrientationEuler(glm::vec3 orientation);
    void setOrientationQuat(glm::quat orientation);

    [[nodiscard]] glm::vec3 getPosition() const;
    [[nodiscard]] glm::vec3 getScale() const;
    [[nodiscard]] glm::vec3 getOrientationEuler() const;
    [[nodiscard]] glm::quat getOrientationQuat() const;

    // Puts every part where its bone is, in model space (resolveModelPose, RigPose.h), and bends the skin, which the
    // GPU does when the rig is next drawn and the pose is another one than it was. Until the first call it is the
    // model's rest pose. A rig with a skin may show it some frames later (PoseUpdateRate). Throws std::invalid_argument
    // for another number of transforms than the model has bones or a value that is not finite, and then keeps the pose
    // it had.
    void setPose(std::span<const BoneTransform> modelSpace);

    [[nodiscard]] std::span<const BoneTransform> getPose() const;

    // How much of each shape key the skin has, in the order of RiggedModel::getShapes: any finite numbers, and they add
    // up. Like the pose, it is for the GPU to do when the rig is next drawn. Until the first call they are the file's
    // rest weights. Throws std::invalid_argument for another number of weights than there are shapes or one that is not
    // finite, and then keeps those it had.
    void setShapeWeights(std::span<const float> weights);

    [[nodiscard]] std::span<const float> getShapeWeights() const;

    // Whether the skin is smoothed in its pose, as it is at first where the model was loaded to be
    // (RigSkin::smoothingReach); for other models it does nothing.
    void setSmoothed(bool smoothed);

    // False for models that were not loaded to be
    [[nodiscard]] bool isSmoothed() const;

    [[nodiscard]] const std::shared_ptr<RiggedModel>& getRiggedModel() const;

    // Of all the parts
    [[nodiscard]] const std::shared_ptr<Material>& getMaterial() const;

    // As RenderObject's, for all the parts
    void setTextureOffset(glm::vec2 offset);
    void setTextureScale(glm::vec2 scale);
    void setTextureScale(float scale);
    void setTextureScroll(glm::vec2 speed);
    void setReflectivity(float reflectivity);
    void setRefractivity(float refractivity);
    void setIndexOfRefraction(float indexOfRefraction);
    void setTwoSided(bool twoSided);
    void setAlphaCutoff(float alphaCutoff);

    [[nodiscard]] glm::vec2 getTextureOffset() const;
    [[nodiscard]] glm::vec2 getTextureScale() const;
    [[nodiscard]] glm::vec2 getTextureScroll() const;
    [[nodiscard]] glm::vec2 getTextureScrollOffset() const;
    [[nodiscard]] float getReflectivity() const;
    [[nodiscard]] float getRefractivity() const;
    [[nodiscard]] float getIndexOfRefraction() const;
    [[nodiscard]] bool isTwoSided() const;
    [[nodiscard]] float getAlphaCutoff() const;

  private:
    // Draws and outlines the parts
    friend class Renderer3D;
    // Skins it
    friend class SkinningPass;
    // Has its acceleration structure follow
    friend class SkinTracer;

    std::shared_ptr<RiggedModel> m_model;
    // One for every part of the model, then the skin's, and at least one
    std::vector<std::shared_ptr<RenderObject>> m_parts;
    // What the application asked for
    std::vector<BoneTransform> m_pose;
    std::vector<float> m_shapeWeights;
    // What the parts, the skin and its bounds have, from when the renderer last had it take those
    std::vector<BoneTransform> m_shownPose;
    std::vector<float> m_shownWeights;
    PoseTurns m_poseTurns;
    bool m_smoothed = true;
    // The model's; null without one
    std::shared_ptr<const SkinGeometry> m_skin;
    LodState m_skinLod;
    // Of the vertices as they were last written, which is not the shown pose while nothing of the rig shows
    AABB m_skinnedBounds;
    SkinHistory m_skinHistory;
    PosedVertices m_posedVertices;
    BlasRefits m_blasRefits;
    // SubmissionWatch::getLosses when the last three were last right
    uint64_t m_skinLosses = 0;

    glm::vec3 m_position { 0.0f };
    glm::vec3 m_scale { 1.0f };
    glm::quat m_orientation { 1.0f, 0.0f, 0.0f, 0.0f };

    // Shows the pose and the shape weights asked for. Different rigs may at once.
    void takePose();

    // Whether the skin's vertices say how far they moved since the frame before
    void setSkinMotion(bool moved);

    // The level of detail the skin is drawn at
    [[nodiscard]] uint32_t getSkinLevel() const;

    void setSkinLevel(uint32_t level);

    // Gives every part its matrix of the object's transform and the shown pose
    void updateParts();

    // Has the skin follow the shown pose and shape weights
    void updateSkin();
  };

} // namespace vke

#endif //VKE_RIGGEDOBJECT_H
