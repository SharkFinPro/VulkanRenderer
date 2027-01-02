#ifndef VKE_RIGGEDMODEL_H
#define VKE_RIGGEDMODEL_H

#include "RiggedModelFile.h"
#include <cstdint>
#include <memory>
#include <span>
#include <vector>

namespace vke {

  class Model;
  class SkinGeometry;

  // A rigged model file's skeleton with its parts uploaded, each as a model of its own (AssetManager::loadRiggedModel).
  // Nothing changes after it was made, so any number of RiggedObjects may share one.
  class RiggedModel {
  public:
    struct Part {
      // The bone it moves with
      uint32_t bone = 0;
      // Whether the model is reflected through the bone's origin, as partMatrix is to be told (RigPose.h)
      bool reflected = false;
      std::shared_ptr<Model> model;
    };

    // What AssetManager read of a rig: the rest pose is in model space, and there is a part or a skin, which is null
    // where the file has none
    RiggedModel(std::vector<RigBone> bones,
                std::vector<BoneTransform> restPose,
                std::vector<Part> parts,
                std::shared_ptr<const SkinGeometry> skin);

    [[nodiscard]] std::span<const RigBone> getBones() const;

    // One transform for every bone, in model space
    [[nodiscard]] std::span<const BoneTransform> getRestPose() const;

    [[nodiscard]] std::span<const Part> getParts() const;

    // The mesh that bends with the bones; null where there is none
    [[nodiscard]] const std::shared_ptr<const SkinGeometry>& getSkin() const;

    // The shape keys of the skin, for RiggedObject::setShapeWeights; none without one
    [[nodiscard]] std::span<const SkinShape> getShapes() const;

    // Whether the skin or any part's model is, as Model::isDoubleSided: pass it to RiggedObject::setTwoSided
    [[nodiscard]] bool isDoubleSided() const;

    // The largest of the skin and the parts' models, as Model::getAlphaCutoff: pass it to RiggedObject::setAlphaCutoff
    [[nodiscard]] float getAlphaCutoff() const;

  private:
    std::vector<RigBone> m_bones;
    std::vector<BoneTransform> m_restPose;
    std::vector<Part> m_parts;
    std::shared_ptr<const SkinGeometry> m_skin;
  };

} // namespace vke

#endif //VKE_RIGGEDMODEL_H
