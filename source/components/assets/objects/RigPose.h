#ifndef VKE_RIGPOSE_H
#define VKE_RIGPOSE_H

#include "ModelFile.h"
#include "RiggedModelFile.h"
#include <glm/mat4x4.hpp>
#include <cstddef>
#include <span>
#include <vector>

// The poses of a rigged model and the parts they move. No device, so it can be checked headless. Model space is what
// the root's transform is relative to.

namespace vke {

  // Puts the bones' transforms relative to their parents into model space. model may be the same span as local. Local
  // rotations need not be unit, as blended ones are not. Throws std::invalid_argument for sizes that differ and for a
  // parent that is neither -1 nor below its bone.
  void resolveModelPose(std::span<const RigBone> bones,
                        std::span<const BoneTransform> local,
                        std::span<BoneTransform> model);

  // The rest pose in model space. Throws as resolveModelPose does for a parent.
  [[nodiscard]] std::vector<BoneTransform> resolveRestPose(std::span<const RigBone> bones);

  // Scaled, then rotated, then moved. The rotation need not be unit.
  [[nodiscard]] glm::mat4 toMatrix(const BoneTransform& transform);

  // Throws std::invalid_argument, its message beginning with call, unless there are boneCount transforms of finite
  // values.
  void requirePose(std::span<const BoneTransform> pose,
                   size_t boneCount,
                   const char* call);

  // Throws std::invalid_argument, its message beginning with call, unless there are 1 to maxRigBones bones, each after
  // its parent and with a finite rest, and parts, each of another of these bones and with geometry that
  // requireTriangles takes.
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
