#ifndef VKE_RIGSMOOTHING_H
#define VKE_RIGSMOOTHING_H

#include "components/pipelines/implementations/vertexInputs/Vertex.h"
#include <cstdint>
#include <span>

// How often to smooth a posed mesh so that it spreads a joint's bend over the same distance however finely the mesh is
// divided. A pass moves every vertex to the mean of its neighbors', taken over the corners of the triangles around it.
// It has to take vertices at one position as one, or a mesh comes apart where its vertices are split, as along a texture
// seam. No device, so it can be checked headless.

namespace vke {

  // How far smoothing spreads a bend, in the mesh's units, for a figure of human size in meters
  constexpr float s_smoothingReach = 0.05f;

  // The most passes smoothing takes. A mesh twice as fine needs four times as many, so a very fine one is smoothed over
  // less than the reach rather than at any cost.
  constexpr uint32_t s_maxSmoothingPasses = 256;

  // How far one pass spreads a bend: the root mean square of the lengths of the triangles' edges. Edges without length
  // and those that are not finite do not count; 0 when none is left. Throws std::invalid_argument unless there are
  // three indices for each triangle, all of a vertex.
  [[nodiscard]] float measureSmoothingStep(std::span<const Vertex> vertices,
                                           std::span<const uint32_t> indices);

  // The passes of that step that spread a bend over the reach, which grows with the square root of their count: the even
  // count nearest to the square of reach / step. Even, as passes write two buffers in turn and the result has to end up
  // in the first. At most s_maxSmoothingPasses, and 0, for no smoothing, when one pass already goes past the reach or
  // either is 0. Throws std::invalid_argument when either is negative or not finite.
  [[nodiscard]] uint32_t countSmoothingPasses(float step,
                                              float reach);

} // namespace vke

#endif //VKE_RIGSMOOTHING_H
