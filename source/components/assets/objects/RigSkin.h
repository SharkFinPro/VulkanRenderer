#ifndef VKE_RIGSKIN_H
#define VKE_RIGSKIN_H

#include "RiggedModelFile.h"
#include "components/pipelines/implementations/vertexInputs/Vertex.h"
#include "utilities/Bounds.h"
#include <glm/mat4x4.hpp>
#include <cstdint>
#include <span>

// How a pose bends a skinned mesh: linear blend skinning, as glTF defines it. No device, so it can be checked headless.

namespace vke {

  // What a joint weighs on a vertex
  struct SkinInfluence {
    uint32_t joint = 0;
    float weight = 0.0f;
  };

  // The strongest of the influences, the earlier of equal ones, scaled to add up to s_skinWeightOne exactly. Each is of
  // another joint, below 65536 as a SkinVertex holds no more, and has a finite weight above 0. Without any the vertex
  // follows joint 0.
  [[nodiscard]] SkinVertex packSkinVertex(std::span<const SkinInfluence> influences);

  // The matrix of each joint, which takes the skin's geometry to where the pose has it in model space. Throws
  // std::invalid_argument unless there is a matrix for each joint and a transform for each joint's bone.
  void resolveSkinMatrices(std::span<const SkinJoint> joints,
                           std::span<const BoneTransform> modelSpace,
                           std::span<glm::mat4> matrices);

  // A vertex in the pose whose matrices these are, one for every joint of the skin
  [[nodiscard]] Vertex skinVertex(const Vertex& vertex,
                                  const SkinVertex& skin,
                                  std::span<const glm::mat4> matrices);

  // A box in model space around every vertex in the pose, from the joints and, where shape keys move vertices, how far
  // each takes those of a joint. Every blended vertex is between the places its joints would put it, so it may be
  // larger than needed but not too small. There is a weight for every shape of a reach, and reaches are in
  // findShapeReaches' order. Throws std::invalid_argument unless there is a transform for each joint's bone.
  [[nodiscard]] AABB skinnedBounds(std::span<const SkinJoint> joints,
                                   std::span<const BoneTransform> modelSpace,
                                   std::span<const ShapeReach> reaches = {},
                                   std::span<const float> shapeWeights = {});

} // namespace vke

#endif //VKE_RIGSKIN_H
