#ifndef VKE_RIGSHAPES_H
#define VKE_RIGSHAPES_H

#include "RiggedModelFile.h"
#include "components/pipelines/implementations/vertexInputs/Vertex.h"
#include <cstddef>
#include <span>
#include <vector>

// How shape keys move the vertices of a skin before its joints do. No device, so it can be checked headless.

namespace vke {

  // The vertex, whose index is its place in the skin, moved by the shapes, of which there is a weight each. Its normal
  // is not unit, which skinVertex makes it.
  [[nodiscard]] Vertex shapeVertex(const Vertex& vertex,
                                   size_t index,
                                   const SkinShapes& shapes,
                                   std::span<const float> weights);

  // How far each shape takes the vertices of each joint, for SkinShapes::reaches: by joint, then by shape, without
  // those that take it nowhere. The skin's vertices, joints, firstDeltas and deltas are as requireShapes wants them.
  [[nodiscard]] std::vector<ShapeReach> findShapeReaches(const RigSkin& skin);

  // Throws std::invalid_argument, its message beginning with call, unless the skin has no deltas or a range of them for
  // every vertex, all finite and of shapes it has, and finite reaches, where it has deltas, of its joints and shapes in
  // findShapeReaches' order, and the rest weights are finite. Whether the reaches are as far as the deltas go is not
  // checked.
  void requireShapes(const RigSkin& skin,
                     const char* call);

  // Throws std::invalid_argument, its message beginning with call, unless there are shapeCount weights, all finite.
  void requireShapeWeights(std::span<const float> weights,
                           size_t shapeCount,
                           const char* call);

} // namespace vke

#endif //VKE_RIGSHAPES_H
