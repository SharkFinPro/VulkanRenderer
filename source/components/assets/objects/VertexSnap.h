#ifndef VKE_VERTEXSNAP_H
#define VKE_VERTEXSNAP_H

#include "components/pipelines/implementations/vertexInputs/Vertex.h"
#include <glm/vec3.hpp>
#include <span>
#include <vector>

namespace vke {

  // The side of a cell of the grid that finds near vertices, in distances. Of several that are near enough, it can decide
  // which one is found.
  inline constexpr double s_snapCellReaches = 16.0;

  // The vertices' positions, those within distance of an earlier vertex's moved onto it. The two sides of a texture seam
  // are often computed separately and differ by rounding (sin(2 pi) is not 0), which would make each side a border of its
  // own to a mesh algorithm. The positions must be finite and distance positive.
  [[nodiscard]] std::vector<glm::vec3> snapPositions(std::span<const Vertex> vertices,
                                                     float distance);

} // namespace vke

#endif //VKE_VERTEXSNAP_H
