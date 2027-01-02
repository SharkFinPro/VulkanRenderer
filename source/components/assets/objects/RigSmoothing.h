#ifndef VKE_RIGSMOOTHING_H
#define VKE_RIGSMOOTHING_H

#include "RiggedModelFile.h"
#include "components/pipelines/implementations/vertexInputs/Vertex.h"
#include <glm/vec3.hpp>
#include <cstdint>
#include <span>
#include <vector>

// What smoothing a posed mesh needs to know of the mesh at rest. A pass moves every point to the mean of its neighbors,
// which spreads a joint's bend over the surface but flattens its shape too, so what the same passes take from the mesh
// at rest is put back afterwards. No device, so it can be checked headless.

namespace vke {

  // How far smoothing spreads a bend, in the mesh's units, for a figure of human size in meters
  constexpr float s_smoothingReach = 0.05f;

  // The most passes smoothing takes. A mesh twice as fine needs four times as many, so a very fine one is smoothed over
  // less than the reach rather than at any cost.
  constexpr uint32_t s_maxSmoothingPasses = 256;

  // The other two points of a triangle around a point, in the triangle's order
  struct SmoothingCorner {
    uint32_t next = 0;
    uint32_t last = 0;
  };

  // A mesh by its points: the vertices at one position that follow the same joints alike are one, so that it does not
  // come apart where they are split, as along a texture seam, and lips that touch at rest still open. Triangles with two
  // corners at one point, or one that is not finite, are left out.
  struct SmoothingMesh {
    // The point of every vertex
    std::vector<uint32_t> points;
    // The first vertex of every point
    std::vector<uint32_t> vertices;
    // Point i has the neighbors from firstNeighbors[i] to firstNeighbors[i + 1], each once and in ascending order
    std::vector<uint32_t> firstNeighbors;
    std::vector<uint32_t> neighbors;
    // Likewise, a corner for each triangle around the point
    std::vector<uint32_t> firstCorners;
    std::vector<SmoothingCorner> corners;
  };

  // What smoothing puts back at a point, from the mesh at rest. Laid out as a shader reads it.
  struct SmoothingRest {
    // From the smoothed point to the point
    glm::vec3 offset { 0.0f };
    float padding1 = 0.0f;
    // Of the triangles around it at rest, weighted by area; 0 without any, or where they face opposite ways and cancel
    glm::vec3 normal { 0.0f };
    float padding2 = 0.0f;
  };

  static_assert(sizeof(SmoothingRest) == 32);

  // Throws std::invalid_argument unless there is a SkinVertex for each vertex and three indices for each triangle, all
  // of a vertex
  [[nodiscard]] SmoothingMesh makeSmoothingMesh(std::span<const Vertex> vertices,
                                                std::span<const SkinVertex> skin,
                                                std::span<const uint32_t> indices);

  // How far one pass spreads a bend: the root mean square of the distances between neighbors; 0 without any. Throws
  // std::invalid_argument unless there are as many vertices as the mesh was made of.
  [[nodiscard]] float measureSmoothingStep(const SmoothingMesh& mesh,
                                           std::span<const Vertex> vertices);

  // The passes of that step that spread a bend over the reach, which grows with the square root of their count: the even
  // count nearest to the square of reach / step. Even, as passes write two buffers in turn and the result has to end up
  // in the first. At most s_maxSmoothingPasses, and 0, for no smoothing, when one pass already goes past the reach or
  // either is 0. Throws std::invalid_argument when either is negative or not finite.
  [[nodiscard]] uint32_t countSmoothingPasses(float step,
                                              float reach);

  // The mesh's points after as many passes, from one position for each, or it throws
  // std::invalid_argument. A point without neighbors stays.
  [[nodiscard]] std::vector<glm::vec3> smoothPoints(const SmoothingMesh& mesh,
                                                    std::vector<glm::vec3> positions,
                                                    uint32_t passes);

  // For every point, what as many passes take from the vertices the mesh was made of. Throws std::invalid_argument
  // unless there are as many.
  [[nodiscard]] std::vector<SmoothingRest> measureSmoothingRest(const SmoothingMesh& mesh,
                                                                std::span<const Vertex> vertices,
                                                                uint32_t passes);

} // namespace vke

#endif //VKE_RIGSMOOTHING_H
