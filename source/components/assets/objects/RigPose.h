#ifndef VKE_RIGPOSE_H
#define VKE_RIGPOSE_H

#include "ModelFile.h"
#include "RiggedModelFile.h"
#include <glm/gtc/quaternion.hpp>
#include <glm/mat4x4.hpp>
#include <cstddef>
#include <span>
#include <vector>

// The poses of a rigged model and the parts they move. No device, so it can be checked headless. Model space is what
// the root's transform is relative to.

namespace vke {

  // Puts the bones' transforms relative to their parents into model space. model may be the same span as local. Local
  // rotations need not be unit. Throws std::invalid_argument for sizes that differ and for a parent that is neither -1
  // nor below its bone.
  void resolveModelPose(std::span<const RigBone> bones,
                        std::span<const BoneTransform> local,
                        std::span<BoneTransform> model);

  // The rest pose in model space. Throws as resolveModelPose does for a parent.
  [[nodiscard]] std::vector<BoneTransform> resolveRestPose(std::span<const RigBone> bones);

  // A pose replaces the rest, which may turn the bone. So to turn a bone from where it rests, give turnFromRest's result
  // as its transform relative to its parent: the rest, turned about its joint in the axes the bone has at rest. Neither
  // rotation need be unit; the result's is.
  [[nodiscard]] BoneTransform turnFromRest(const BoneTransform& rest,
                                           glm::quat turn);

  // How far local, which is relative to the parent too, has the bone turned from its rest, whatever the axis: radians in
  // [0, pi], 0 at rest. The rotations need not be unit.
  [[nodiscard]] float angleFromRest(const BoneTransform& rest,
                                    const BoneTransform& local);

  // Poses are blended relative to the parents, before resolveModelPose, so each bone turns about its joint and keeps
  // its length; blending model space poses would shorten limbs. The blends' rotations come out unit, those of
  // the inputs need not be, and blended may be the same span as any input. A bone mirrored in one pose but not in
  // another passes through scale 0. They allocate nothing and throw std::invalid_argument, before anything is written,
  // for sizes that differ and for bad weights.

  struct WeightedPose {
    // Relative to the parents
    std::span<const BoneTransform> pose;
    float weight = 0.0f;
  };

  // The mean of the poses by weight. The weights are finite and at least 0, with a positive finite total, which they
  // are divided by. A pose of weight 0 has no part in the result. Also throws for no poses.
  // Where a bone's rotations are all within 180 degrees of each other, their order does not matter and the result
  // follows the weights smoothly. Further apart there is no one mean: it depends on the order and may jump as weights change.
  void blendPoses(std::span<const WeightedPose> poses,
                  std::span<BoneTransform> blended);

  // Weight 0 gives from and weight 1 gives to
  void blendPoses(std::span<const BoneTransform> from,
                  std::span<const BoneTransform> to,
                  float weight,
                  std::span<BoneTransform> blended);

  // Each bone goes from base to layer by weight * boneWeights[bone]; all of these are in [0, 1]
  void layerPose(std::span<const BoneTransform> base,
                 std::span<const BoneTransform> layer,
                 std::span<const float> boneWeights,
                 float weight,
                 std::span<BoneTransform> blended);

  // Bone weights for layerPose: 1 for root and every bone below it, 0 for the others. Throws std::invalid_argument for
  // a root out of range and as resolveModelPose does for a parent.
  [[nodiscard]] std::vector<float> subtreeWeights(std::span<const RigBone> bones,
                                                  size_t root);

  // Scaled, then rotated, then moved. The rotation need not be unit.
  [[nodiscard]] glm::mat4 toMatrix(const BoneTransform& transform);

  // Throws std::invalid_argument, its message beginning with call, unless there are boneCount transforms of finite
  // values.
  void requirePose(std::span<const BoneTransform> pose,
                   size_t boneCount,
                   const char* call);

  // Throws std::invalid_argument, its message beginning with call, unless there are 1 to maxRigBones bones, each after
  // its parent and with a finite rest, and a skin or parts. Each part is of another of these bones, and the skin's
  // vertices name its joints and those the bones; both have geometry that requireTriangles takes. A joint has a finite
  // inverse bind matrix, and bounds if it moves a vertex. The skin's shapes are as requireShapes wants them.
  void requireRig(const RiggedModelFile& file,
                  const char* call);

  // Whether the bone, as the rest pose has it, mirrors its part, which rigPartFile then reflects
  [[nodiscard]] bool isReflectedPart(const BoneTransform& restBone);

  // A part as a model's file. A mirrored bone's matrix would show a one-sided part inside out: the raster passes and
  // rays both take the facing from the winding. So where restPose has the bone mirrored, the geometry is a copy
  // reflected through the bone's origin, which partMatrix undoes with a determinant that stays positive. Otherwise it is
  // shared. file must pass requireRig, restPose be its rest pose and part be below the number of parts.
  [[nodiscard]] ModelFile rigPartFile(const RiggedModelFile& file,
                                      size_t part,
                                      std::span<const BoneTransform> restPose);

  // What places a part's geometry where its bone is; reflected as rigPartFile made it
  [[nodiscard]] glm::mat4 partMatrix(const BoneTransform& bone,
                                     bool reflected);

} // namespace vke

#endif //VKE_RIGPOSE_H
